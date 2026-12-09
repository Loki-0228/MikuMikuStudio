#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/viewport_render_scale.hpp"
#if defined(MMD_ENABLE_DX12) && MMD_ENABLE_DX12
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mme_material_colors.hpp"
#include "sampler_state_snapshot.hpp"
#include "classic_msaa_resolve.hpp"
#include "classic_depth_transfer.hpp"
#include "../plugins/dx12_readback_host.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/viewport_presentation_windows.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include <BulletDynamics/Dynamics/btDiscreteDynamicsWorld.h>
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/model_alpha_pass.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include <mms/compute_deformer.h>
#include "mikumikustudio/mmv4mms.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/deformed_mesh_capture.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "../io/mesh_bake_replay.hpp"
#include "mikumikustudio/native_mesh_types.hpp"
#include "mesh_bake_geometry.hpp"
#include "mikumikustudio/transparent_capture.hpp"
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <exception>
#include <mms/cpp/dx9_toon_color.hpp>
#include <mms/dx12_material.h>
#include <mms/dx12_depth.hpp>
#include <mms/dx12_depth_value.hpp>
#include <mms/dx12_color.hpp>
#include <mms/dx12_viewport.h>
#include "../plugins/dx12_postprocess_host.hpp"
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <chrono>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <numeric>
#include <optional>
#include <regex>
#include "fxaa_shader.hpp"
#include "smaa_shader.hpp"
#include "antialias_shader.hpp"
#include "../../third_party/smaa/AreaTex.h"
#include "../../third_party/smaa/SearchTex.h"
#include "d3d12_native_shaders.hpp"
#include "mme_effect_clock.hpp"
#include "d3d12_export_history.hpp"
#include "mikumikustudio/skinning_backend.hpp"
#include "ground_geometry.hpp"
#include "d3d12_viewport_bones.hpp"
#include "d3d12_viewport_indices.hpp"
#include "d3d12_viewport_vertices.hpp"
#include "d3d12_viewport_playback.hpp"
#include "d3d12_frame_gravity.hpp"
#include "model_toon.hpp"
#include "mikumikustudio/adaptive_shadow.hpp"
#include "mikumikustudio/antialias.hpp"

namespace mikumikustudio {
namespace {
using Microsoft::WRL::ComPtr;
constexpr bool ScriptFilterSupported(D3D12_FILTER filter, bool anisoPointMip) noexcept {
    return (static_cast<unsigned>(filter) & ~0x15u) == 0 || filter == D3D12_FILTER_ANISOTROPIC ||
        (filter == D3D12_FILTER_MIN_MAG_ANISOTROPIC_MIP_POINT && anisoPointMip);
}
static_assert(!ScriptFilterSupported(D3D12_FILTER_MIN_MAG_ANISOTROPIC_MIP_POINT, false) &&
    ScriptFilterSupported(D3D12_FILTER_MIN_MAG_ANISOTROPIC_MIP_POINT, true) &&
    ScriptFilterSupported(D3D12_FILTER_ANISOTROPIC, false) &&
    !ScriptFilterSupported(static_cast<D3D12_FILTER>(0x56), true));
constexpr D3D12_RESOURCE_STATES kSceneIndices = D3D12_RESOURCE_STATE_INDEX_BUFFER |
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

void ApplyNativeVertexPatch(const void* model, double seconds, gpu::Vertex* vertices, unsigned vertexCount) {
    std::vector<deformed_mesh_capture::Mesh> patches;
    std::string error;
    if (!mesh_bake_cache::Sample(model, seconds, patches, error)) throw std::runtime_error(error);
    for (const auto& patch : patches) {
        const auto count = patch.positions.size();
        if (!patch.vertexPatch || patch.sourceVertices.size() != count ||
            (!patch.normals.empty() && patch.normals.size() != count))
            throw std::runtime_error("Invalid native model vertex patch");
        for (std::size_t i = 0; i < count; ++i) {
            const auto index = patch.sourceVertices[i];
            if (index == UINT32_MAX) continue;
            if (index >= vertexCount) throw std::runtime_error("Cached source vertex is out of range");
            auto& vertex = vertices[index];
            const auto& point = patch.positions[i];
            const float position[]{point[0], point[1], -point[2]};
            if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
                throw std::runtime_error("Invalid cached vertex position");

            if (!patch.normals.empty()) {
                const auto& n = patch.normals[i];
                const double length = std::hypot(double(n[0]), double(n[1]), double(n[2]));
                if (!std::isfinite(length)) throw std::runtime_error("Invalid cached vertex normal");
                const double divisor = length > 1e-8 ? length : 1.0;
                vertex.normal[0] = static_cast<float>(n[0] / divisor);
                vertex.normal[1] = static_cast<float>(n[1] / divisor);
                vertex.normal[2] = static_cast<float>(-n[2] / divisor);
                vertex.type = 5;
            }
            if (vertex.type == 5) {
                std::copy_n(position, 3, vertex.position);
            } else {
                // Keep the live skinned normal when the patch only carries positions.
                vertex.type |= 0x100;
                vertex.center[3] = position[0];
                vertex.r0[3] = position[1];
                vertex.r1[3] = position[2];
            }
        }
    }
}

struct VertexPatchInputs {
    std::bitset<kModelSlotCount> models;
    std::vector<std::uint64_t> samples;
    std::uint64_t revision = 0;
    bool SameBinding(const VertexPatchInputs& other) const {
        return models == other.models && revision == other.revision;
    }
    bool operator!=(const VertexPatchInputs& other) const {
        return !SameBinding(other) || samples != other.samples;
    }
};

uint64_t nextGeneration = 0;
bool cpuRequested = false;
struct MeshCaptureState {
    bool active = false;
    bool selectedOnly = false;
    bool ready = false;
    std::string error;
    std::vector<deformed_mesh_capture::Mesh> nativeMeshes;
    std::vector<deformed_mesh_capture::Mesh> renderedMeshes;
};
MeshCaptureState meshCapture;
struct VideoSampleInput {
    unsigned width, height;
    uint32_t outputFrame, sampleIndex;
    int timelineFrame;
    double timelineSeconds;
    uint32_t mode;
};

void Check12(HRESULT hr,const char* name) {
    if(FAILED(hr)) {char text[180];sprintf_s(text,"%s: 0x%08lx",name,hr);throw std::runtime_error(text);}
}
D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b,
                              UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER result{};result.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    result.Transition={r,subresource,a,b};return result;
}
ComPtr<ID3DBlob> Compile(const char* source,const char* entry,const char* target) {
    ComPtr<ID3DBlob> code,error;
    HRESULT hr=graphics_runtime::Compile(source,strlen(source),"native",nullptr,nullptr,entry,target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error);
    if(FAILED(hr)&&error)throw std::runtime_error(static_cast<const char*>(error->GetBufferPointer()));
    Check12(hr,"native shader compile");return code;
}
LRESULT CALLBACK NativeWindow(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
    if(message==WM_NCHITTEST)return HTTRANSPARENT;
    return DefWindowProcW(hwnd,message,w,l);
}

constexpr char kGroundGridShader[] = R"(
struct GridVertex { float3 position; uint color; };
StructuredBuffer<GridVertex> grid : register(t0);
cbuffer Camera : register(b0) { row_major float4x4 worldViewProjection; }
struct Varyings { float4 position : SV_Position; float3 color : COLOR0; };
Varyings vs(uint id : SV_VertexID) {
    GridVertex vertex = grid[id];
    Varyings output;
    output.position = mul(float4(vertex.position, 1), worldViewProjection);
    output.color = float3((vertex.color >> 16) & 255, (vertex.color >> 8) & 255,
                          vertex.color & 255) / 255;
    return output;
}
float4 ps(Varyings input) : SV_Target { return float4(input.color, 1); }
)";

struct Native {
    gpu::Skinning skin;
    bool anisoPointMipSupported = false;
    uint32_t raytracingTier = 0;
    uint64_t textureCacheRevision = 1;
    struct FrameDataContext {
        Native* owner = nullptr;
        MMDApp* app = nullptr;
        unsigned slot = 0;
        ID3D12GraphicsCommandList* commands = nullptr;
        ID3D12Resource* skinnedVertices = nullptr;
        uint32_t skinnedVertexCount = 0;
    };
    std::array<FrameDataContext, 3> frameDataContexts{};
    HWND presentationWindow=nullptr;
    HWND window=nullptr;
    RECT windowFrame{}, windowScene{};
    bool viewportPresented = false;
    Dx12PreviewSubmission historySubmission;
    bool presentationSuspended = false;
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12DescriptorHeap> rtvs,dsvs,srvs;
    ComPtr<ID3D12RootSignature> drawRoot;
    std::array<ComPtr<ID3D12PipelineState>,60> drawPso;
    std::array<D3D12_GRAPHICS_PIPELINE_STATE_DESC,60> drawPipelines{};
    ComPtr<ID3DBlob> drawVertexShader, drawPixelShader, scenePixelShader;
    mms::dx12::DepthValueClear scriptDepthClear;
    std::map<DXGI_FORMAT, ComPtr<ID3D12PipelineState>> scriptMipPipelines;
    ComPtr<ID3DBlob> gridVertexShader, gridPixelShader;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC gridPipeline{};
    struct ScenePipeline {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
        ComPtr<ID3D12PipelineState> pso;
    };
    std::map<std::tuple<unsigned, unsigned, std::array<DXGI_FORMAT, 4>, DXGI_FORMAT, UINT, UINT>, ScenePipeline> scenePipelines;
    std::map<unsigned, ScenePipeline> mainStencilPipelines;
    std::map<std::tuple<unsigned, std::array<DXGI_FORMAT, 4>, DXGI_FORMAT, UINT, UINT, bool, bool>, ScenePipeline> projectedPipelines;
    ComPtr<ID3D12RootSignature> gridRoot;
    std::array<ComPtr<ID3D12PipelineState>,5> gridPso;
    unsigned sampleIndex=0, allocatedSampleIndex=~0u;
    ComPtr<ID3D12Resource> gridVertices;
    ComPtr<ID3D12RootSignature> sortRoot;
    ComPtr<ID3D12PipelineState> sortPso;
    ComPtr<ID3D12Fence> fence;
    HANDLE event=nullptr;UINT64 sequence=0;
    unsigned width=0,height=0,displayWidth=0,displayHeight=0,rtvStep=0,srvStep=0;
    using ScriptInputs = std::array<MmsDx12GeometryInputV1, MMS_DX12_GEOMETRY_EXTENDED_INPUTS>;
    using ScriptSamplers = std::array<D3D12_SAMPLER_DESC, MMS_DX12_GEOMETRY_SAMPLERS>;
    ScriptSamplers defaultSamplers{};
    unsigned samplerStep = 0;
    struct ScriptUniformPatch {
        ComPtr<ID3D12Resource> source;
        uint64_t sourceOffset;
        uint32_t destinationOffset, bytes;
    };
    struct ScriptBindings {
        ComPtr<ID3D12Resource> depthValue;
        ComPtr<ID3D12PipelineState> pipeline;
        std::array<std::vector<uint8_t>, 2> uniforms;
        std::array<std::vector<ScriptUniformPatch>, 2> uniformPatches;
        ScriptInputs inputs;
        std::array<ScriptSamplers, 2> samplers{};
        std::array<uint32_t, 2> samplerMasks{};
        unsigned register0Stages = 0;
    };
    MmsDx12EffectClocksV1 effectClocks{};
    uint64_t renderSerial = 0;
    static constexpr unsigned ProjectedTextureStart = 30000 * 3 + 3;
    static constexpr unsigned NullShadowSrv = ProjectedTextureStart + 9;
    static constexpr unsigned HudTextureStart = NullShadowSrv + 1;
    static constexpr unsigned HudTexturesPerFrame = 3;
    // Preserve the reserved HUD SRV slot so later descriptor ranges remain stable.
    static constexpr unsigned HudOverlaySrv = HudTextureStart + HudTexturesPerFrame * 3;
    static constexpr unsigned ScriptDescriptorStart = HudOverlaySrv + 1;
    static constexpr unsigned ScriptDescriptorsPerFrame = 1024 * MMS_DX12_GEOMETRY_EXTENDED_INPUTS;
    struct StencilAttachment {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12DescriptorHeap> dsv;
    };
    struct Frame {
        ComPtr<ID3D12Resource> display,displayCapture,color,depth,multisampleColor,resolvedDepth,sourceIndices,indices,constants,capture,sortKeys;
        ComPtr<ID3D12Resource> rtBlas, rtTlas, rtScratch, rtInstance;
        uint64_t resolvedDepthSerial = 0, rtTlasSerial = 0;
        uint32_t rtInstanceCount = 0;
        ComPtr<ID3D12Resource> offscreenConstants, projectedConstants, offscreenProjectedConstants;
        ComPtr<ID3D12Resource> fallbackSceneResolve;
        StencilAttachment projectedDepth, mainStencil;
        bool offscreenConstantsReady = false, offscreenProjectedConstantsReady = false;
        D3D12_GPU_VIRTUAL_ADDRESS geometrySource = 0;
        std::array<float, 16> fittedShadowMatrix{};
        ComPtr<ID3D12CommandAllocator> allocator, assetAllocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12GraphicsCommandList> effectList, presentList, assetList, layerList;
        ComPtr<ID3D12Resource> layerBaseCopy;
        ComPtr<ID3D12GraphicsCommandList> timestampList;
        ComPtr<ID3D12GraphicsCommandList> postprocessTail;
        std::vector<ComPtr<ID3D12GraphicsCommandList>> postprocessLists;
        std::vector<ID3D12CommandList*> submission;
        ComPtr<ID3D12Resource> timestamps;
        int timedFrame = 0;
        bool timingPending = false, timedSkin = false;
        bool timingDisplayCapture = false;
        RECT timedDisplayFrame{}, timedDisplayScene{};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT timedDisplayFootprint{};
        UINT64 timedDisplayBytes = 0;
        unsigned timedWidth = 0, timedHeight = 0;
        std::vector<ComPtr<IUnknown>> retained;
        UINT64 done=0;bool indicesReady=false;
        std::uint64_t uploadedModelIndexRevision = 0;
        std::uint64_t syncedIndexRevision = 0;
        std::vector<ComPtr<ID3D12Resource>> uploads;
        std::vector<ComPtr<ID3D12PipelineState>> materialPipelines;
        std::vector<ScriptInputs> scriptInputs;
        struct MipViews {
            ComPtr<ID3D12DescriptorHeap> rtv;
            unsigned srvIndex;
        };
        std::map<ID3D12Resource*, MipViews> scriptMipViews;
        struct AssetMipPage {
            ComPtr<ID3D12DescriptorHeap> srv, rtv;
            UINT used = 0;
        };
        std::vector<AssetMipPage> assetMipPages;
        unsigned scriptMipDescriptors = 0;
        ComPtr<ID3D12DescriptorHeap> scriptSamplerHeap;
        std::vector<ScriptSamplers> scriptSamplers;
        struct UniformPage {
            ComPtr<ID3D12Resource> resource;
            ComPtr<ID3D12Resource> gpu;
            uint8_t* bytes = nullptr;
        };
        std::vector<UniformPage> scriptUniformPages;
        std::exception_ptr scriptRecordingError;
        bool recordingOffscreen = false;
        size_t scriptUniformCursor = 0;
        bool assetListOpen = false;
        uint64_t renderSerial = 0;
        void ClearRetained() noexcept {
            scriptRecordingError = nullptr;
            scriptUniformCursor = 0;
            assetListOpen = false;
            offscreenConstantsReady = offscreenProjectedConstantsReady = false;
            scriptInputs.clear();
            scriptMipViews.clear();
            assetMipPages.clear();
            scriptMipDescriptors = 0;
            scriptSamplers.clear();
            retained.clear();
            materialPipelines.clear();
        }
        static MmsResult MMS_CALL Retain(void* context, IUnknown* object) noexcept {
            if (!context || !object) return MMS_E_ARGUMENT;
            auto& frame = *static_cast<Frame*>(context);
            try {
                frame.retained.emplace_back(object);
                return MMS_OK;
            } catch (...) {
                return MMS_E_FAILED;
            }
        }
    };
    std::array<Frame,3> frames;
    ComPtr<ID3D12Resource> resolvedDisplayColor;
    IDirect3DDevice9* measuredAssetDevice = nullptr;
    uint64_t measuredAdapterId = 0, measuredResetGeneration = 0;
    std::array<std::optional<bool>,4> displayResolveModes;
    std::map<std::tuple<DXGI_FORMAT, UINT, UINT>, std::optional<MmsDx12DepthTransferV1>> depthTransferModes;
    bool useSrgbResolve = false;
    ComPtr<ID3D12QueryHeap> timestampHeap;
    UINT64 timestampFrequency = 0;

    bool StartFrameTiming(Frame& frame) {
        frame.timingDisplayCapture = false;
        static const bool enabled = [] {
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"MMS_DX12_GPU_TIMING", value, ARRAYSIZE(value)) == 1 && value[0] == L'1';
        }();
        if (!enabled) return false;
        if (!timestampHeap) {
            if (FAILED(skin.Queue()->GetTimestampFrequency(&timestampFrequency)) || !timestampFrequency) return false;
            const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 4 * UINT(frames.size()), 0};
            if (FAILED(Device()->CreateQueryHeap(&desc, IID_PPV_ARGS(&timestampHeap)))) return false;
        }
        Buffer(frame.timestamps, 4 * sizeof(UINT64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        return true;
    }

    static const std::wstring& TimingCaptureDirectory() {
        static const auto directory = [] {
            wchar_t value[MAX_PATH]{};
            const DWORD size = GetEnvironmentVariableW(L"MMS_DX12_GPU_CAPTURE", value, ARRAYSIZE(value));
            if (!size || size >= ARRAYSIZE(value)) return std::wstring{};
            const DWORD attributes = GetFileAttributesW(value);
            if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
                return std::wstring{};
            return std::wstring(value, size);
        }();
        return directory;
    }

    static bool TimingCaptureDisplayEnabled() {
        static const bool enabled = [] {
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"MMS_DX12_GPU_CAPTURE_DISPLAY", value, ARRAYSIZE(value)) == 1 && value[0] == L'1';
        }();
        return enabled;
    }

    void PublishTimingDisplayCapture(Frame& frame) {
        const auto& directory = TimingCaptureDirectory();
        if (!frame.timingDisplayCapture || !frame.displayCapture || directory.empty()) return;
        const auto prefix = directory + L"\\" + std::to_wstring(frame.renderSerial) + L"-" +
            std::to_wstring(frame.timedFrame);
        const auto imagePath = prefix + L".display.bmp";
        const auto& footprint = frame.timedDisplayFootprint;
        const auto bytes = frame.timedDisplayBytes;
        void* mapped = nullptr;
        const D3D12_RANGE read{0, size_t(bytes)}, noWrite{0, 0};
        if (FAILED(frame.displayCapture->Map(0, &read, &mapped))) return;
        FILE* file = nullptr;
        if (_wfopen_s(&file, imagePath.c_str(), L"wb") || !file) {
            frame.displayCapture->Unmap(0, &noWrite);
            return;
        }
        const UINT width = footprint.Footprint.Width, height = footprint.Footprint.Height, rowBytes = width * 4;
        BITMAPFILEHEADER header{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
        header.bfSize = header.bfOffBits + rowBytes * height;
        BITMAPINFOHEADER bitmap{};
        bitmap.biSize = sizeof(bitmap);
        bitmap.biWidth = LONG(width);
        bitmap.biHeight = -LONG(height);
        bitmap.biPlanes = 1;
        bitmap.biBitCount = 32;
        bitmap.biCompression = BI_RGB;
        bool complete = fwrite(&header, sizeof(header), 1, file) == 1 &&
            fwrite(&bitmap, sizeof(bitmap), 1, file) == 1;
        const auto* pixels = static_cast<const char*>(mapped) + footprint.Offset;
        for (UINT row = 0; row < height; ++row)
            complete = (fwrite(pixels + size_t(row) * footprint.Footprint.RowPitch, rowBytes, 1, file) == 1) && complete;
        frame.displayCapture->Unmap(0, &noWrite);
        complete = fclose(file) == 0 && complete;
        if (!complete) return;
        const auto metadataPath = prefix + L".display.json";
        if (_wfopen_s(&file, metadataPath.c_str(), L"wb") || !file) return;
        const auto& window = frame.timedDisplayFrame;
        const auto& scene = frame.timedDisplayScene;
        fprintf(file, "{\"surface\":\"display\",\"serial\":%llu,\"frame\":%d,\"width\":%u,\"height\":%u,"
            "\"windowFrame\":[%ld,%ld,%ld,%ld],\"windowScene\":[%ld,%ld,%ld,%ld],"
            "\"sceneInDisplay\":[%ld,%ld,%ld,%ld],\"complete\":true}\n",
            static_cast<unsigned long long>(frame.renderSerial), frame.timedFrame, width, height,
            window.left, window.top, window.right, window.bottom, scene.left, scene.top, scene.right, scene.bottom,
            scene.left-window.left, scene.top-window.top, scene.right-window.left, scene.bottom-window.top);
        fclose(file);
    }

    void PublishTimingCapture(Frame& frame) {
        const auto& directory = TimingCaptureDirectory();
        if (!frame.capture || directory.empty()) return;
        const auto path = directory + L"\\" + std::to_wstring(frame.renderSerial) + L"-" +
            std::to_wstring(frame.timedFrame) + L".bmp";
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 bytes = 0;
        const auto desc = frame.color->GetDesc();
        Device()->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"wb") || !file) return;
        const D3D12_RANGE read{0, size_t(bytes)}, noWrite{0, 0};
        void* mapped = nullptr;
        if (SUCCEEDED(frame.capture->Map(0, &read, &mapped))) {
            const auto rowBytes = frame.timedWidth * 4;
            BITMAPFILEHEADER header{};
            header.bfType = 0x4d42;
            header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
            header.bfSize = header.bfOffBits + rowBytes * frame.timedHeight;
            BITMAPINFOHEADER bitmap{};
            bitmap.biSize = sizeof(bitmap);
            bitmap.biWidth = LONG(frame.timedWidth);
            bitmap.biHeight = -LONG(frame.timedHeight);
            bitmap.biPlanes = 1;
            bitmap.biBitCount = 32;
            bitmap.biCompression = BI_RGB;
            fwrite(&header, sizeof(header), 1, file);
            fwrite(&bitmap, sizeof(bitmap), 1, file);
            const auto* pixels = static_cast<const char*>(mapped) + footprint.Offset;
            for (UINT row = 0; row < frame.timedHeight; ++row)
                fwrite(pixels + size_t(row) * footprint.Footprint.RowPitch, rowBytes, 1, file);
            frame.capture->Unmap(0, &noWrite);
        }
        fclose(file);
    }

    void PublishFrameTiming(Frame& frame) {
        if (!frame.timingPending) return;
        frame.timingPending = false;
        PublishTimingCapture(frame);
        PublishTimingDisplayCapture(frame);
        void* mapped = nullptr;
        const D3D12_RANGE read{0, 4 * sizeof(UINT64)}, noWrite{0, 0};
        if (FAILED(frame.timestamps->Map(0, &read, &mapped))) return;
        UINT64 stamps[4]{};
        std::memcpy(stamps, mapped, sizeof(stamps));
        frame.timestamps->Unmap(0, &noWrite);
        if (stamps[3] < stamps[2] || (frame.timedSkin && stamps[1] < stamps[0])) return;
        const double scale = 1000.0 / double(timestampFrequency);
        const double skinMs = frame.timedSkin ? (stamps[1] - stamps[0]) * scale : 0;
        const double drawMs = (stamps[3] - stamps[2]) * scale;
        runtime_log::Trace("dx12-gpu-frame frame=%d serial=%llu size=%ux%u gpu_ms=%.4f skin_ms=%.4f render_ms=%.4f",
            frame.timedFrame, static_cast<unsigned long long>(frame.renderSerial), frame.timedWidth, frame.timedHeight,
            skinMs + drawMs, skinMs, drawMs);
    }
    struct Texture {ComPtr<IDirect3DTexture9> source;ComPtr<ID3D12Resource> gpu;};
    std::map<IDirect3DTexture9*,Texture> textures;
    static constexpr MmsDx12TextureModulationV1 neutralModulation{{{}, {1, 1, 1, 1}, {}, {1, 1, 1, 1}}};
    struct Draw {
        unsigned first,count,textureSlot;bool alpha,edge,twoSided,additive;
        float materialAmbient[4],emissive[4],specular[4],toonColor[4];unsigned sphereMode;
        float fxAmbient[4], fxEmissive[4];
        float fxEdgeColor[4], fxToonColor[4];
        D3DMATERIAL9 fxMaterial;
        bool castsShadow, receivesShadow, shadowTwoSided, castsGroundShadow, zplotCaster;
        bool fixedModelLight;
        bool mmeShaderMaterial = false, mmeShaderOutline = false;
        bool halfTransparentModel = false;
        ID3D12Resource *diffuseTexture, *toonTexture, *sphereTexture;
        bool diffuseAlpha, modelEffect;
        unsigned modelSlot, materialIndex, vertexBase;
        bool accessory = false, carrierOnly = false;
        bool capturedEffectGeometry = false;
        unsigned accessoryOrder = 0;
        MmsDx12TextureModulationV1 modulation = neutralModulation;
        MmsMmeDrawCountsV1 counts{};
    };
    static uint32_t BodyEffectMode(const Draw& draw, bool accessoryEffectFrame) noexcept {
        // MME selects object_ss when MMS enters its shader material renderer.
        // A model material's PMX shadow-reception bit only affects lighting.
        const bool shaderPass = draw.accessory ? accessoryEffectFrame && draw.receivesShadow : draw.mmeShaderMaterial;
        return shaderPass ? MMS_DX12_GEOMETRY_OBJECT_SS : MMS_DX12_GEOMETRY_OBJECT;
    }
    struct AccessoryMesh {
        NativeShadowBounds shadowBounds;
        ComPtr<IUnknown> source;
        std::vector<gpu::Vertex> vertices;
        std::vector<std::vector<uint32_t>> subsets;
    };
    std::map<unsigned, AccessoryMesh> accessoryMeshes;
    struct AccessoryReplay {
        AccessoryMesh mesh;
        std::vector<std::uint64_t> samples;
        std::array<float, 16> world{};
        std::uint64_t binding = 0, revision = 0;
    };
    std::map<unsigned, AccessoryReplay> accessoryReplays;
    std::uint64_t accessoryReplayRevision = 0;
    ComPtr<ID3D12Resource> accessoryScreen;
    bool accessoryUsesScreen = false;
    GpuModelInput packed,one;
    std::vector<unsigned> indices;
    std::vector<Draw> draws;
    MmsDx12SamplerStateSnapshotV1 samplerSnapshot{};
    std::map<std::string, std::vector<NativeSamplerWrite>> stockSamplerWrites;

    MmsDx12SamplerStateSnapshotV1 DrawSamplerState(MMDApp& app, const Draw& draw, uint32_t mode) {
        auto snapshot = samplerSnapshot;
        const auto write = [&](DWORD slot, D3DSAMPLERSTATETYPE type, DWORD value) {
            WriteNativeSamplerState(snapshot, slot, type, value);
        };
        if (draw.accessory && int(draw.accessoryOrder) >= app.AccessoryRenderSplitOrder())
            WriteModelTailSamplerAddress(write);
        const bool body = mode == MMS_DX12_GEOMETRY_OBJECT || mode == MMS_DX12_GEOMETRY_OBJECT_SS;
        if (!draw.accessory && body && !draw.mmeShaderMaterial)
            WriteModelToonSamplerAddress(write);
        if (!draw.accessory && mode == MMS_DX12_GEOMETRY_EDGE &&
            std::any_of(draws.begin(), draws.end(), [](const Draw& item) {
                return !item.accessory && !item.mmeShaderMaterial && item.count && item.materialAmbient[3] > 0;
            }))
            WriteModelToonSamplerAddress(write);
        const char* technique = nullptr;
        if (mode == MMS_DX12_GEOMETRY_ZPLOT) technique = "ZValuePlotTec";
        else if (mode == MMS_DX12_GEOMETRY_EDGE && draw.mmeShaderOutline) technique = "ColorRenderTec";
        else if (mode == MMS_DX12_GEOMETRY_OBJECT_SS) {
            if (draw.accessory) {
                technique = draw.diffuseTexture ?
                    (draw.sphereTexture ? "DiffuseBSSphiaTexTec" :
                        draw.sphereMode ? "DiffuseBSSphiaTec" : "DiffuseBSTextureTec") :
                    "DiffuseBufferShadowTec";
            } else if (draw.diffuseTexture) {
                technique = draw.sphereTexture ?
                    (draw.sphereMode == 3 ? "BShadowTextureTexCd2Tec" : "BShadowSphiaTextureTec") :
                    "BShadowTextureTec";
            } else technique = draw.sphereTexture ?
                (draw.sphereMode == 3 ? "BShadowTexCd2Tec" : "BShadowSphiaTec") : "BufferShadowTec";
        }
        if (technique) {
            const auto [entry, added] = stockSamplerWrites.try_emplace(technique);
            if (added) entry->second = CaptureStockSamplerWrites(app.Renderer()->effect, technique);
            for (const auto& [slot, type, value] : entry->second) write(slot, type, value);
        }
        return snapshot;
    }

    struct VertexRange {
        unsigned first, count;
        bool operator==(const VertexRange& other) const { return first == other.first && count == other.count; }
    };
    std::vector<VertexRange> shadowModelRanges;
    bool hasShadowGeometry = false;
    std::vector<MmsDx12ViewportMaterialV1> viewportMaterials;
    std::vector<MmsDx12DeformerRangeV1> deformerRanges;
    int lastDeformerTimelineFrame = -1;
    double lastDeformerTimeSeconds = 0.0;
    bool hasLastDeformerTimeline = false;
    std::vector<MmsDx12ViewportMaterialStyleV1> viewportMaterialStyles;
    std::vector<MmsDx12ViewportMaterialShadowV1> viewportMaterialShadows;
    std::vector<MmsDx12SceneObjectV1> viewportObjects;
    std::vector<uint32_t> viewportAssignmentMaterialCounts;
    std::vector<uint32_t> viewportDrawMaterialCounts;
    std::vector<MmsDx12TextureModulationV1> viewportCarrierModulations;
    std::vector<MmsDx12ViewportMaterialIdentityV1> viewportMaterialIdentities;
    std::map<std::pair<unsigned, unsigned>, std::wstring> viewportMaterialNames;
    std::map<unsigned, std::shared_ptr<const std::vector<std::wstring>>> accessoryMaterialNames;
    struct ViewportScene {
        uint64_t revision = 0;
        uint64_t geometry = 0;
        int timelineFrame = 0;
        unsigned width = 0, height = 0;
        bool sorting = false;
        std::array<float, 22> cameraAndLight{};
        std::vector<gpu::Bone> bones;
        std::vector<unsigned> indices;
        std::vector<MmsDx12ViewportMaterialV1> materials;
        std::vector<MmsDx12ViewportMaterialStyleV1> styles;
        std::vector<uint32_t> accessoryState;
        unsigned consecutivePoseChanges = 0;
        bool valid = false;
    } viewportScene;
    std::vector<uint32_t> aaAccessoryState;
    bool simulatedGeometry = false;
    bool viewportNeedsFrame = false;
    std::vector<unsigned char*> modelIdentity;
    std::vector<std::uint64_t> geometryStamp;
    std::vector<std::uint64_t> accessorySampleRevisions;
    VertexPatchInputs vertexPatches;
    std::uint64_t geometryRevision=0;
    unsigned lastSlot=0;
    bool captureEnabled=false;
    bool previewRetry=false;
    ViewportPreparationWorker preparationWorker;
    ViewportBonePreparation bonePreparation{preparationWorker};
    ViewportIndexPreparation indexPreparation{preparationWorker};
    ViewportVertexPreparation vertexPreparation{preparationWorker};
    // True when the previous interactive frame already had to rebuild the
    // geometry, i.e. a burst of edits rather than a single isolated edit.
    bool rebuiltGeometryLastFrame = false;
    ViewportPlaybackSample pendingPlaybackSample;
    bool lastSorted=false;
    gpu::Ticket lastTicket{};
    std::array<float,4> lastDepth{};
    bool pluginUsed = false;
    bool videoExportLease = false;
    bool videoViewportPass = false;
    const uint64_t generation = ++nextGeneration;
    struct Constants {
        float wvp[16],wv[16],light[4],lightColor[4],materialAmbient[4],emissive[4],specular[4];
        float outlineViewport[4],flags[4],previousWvp[16],motionWvp[16],previousWv[16];
        float shadowProjection[16], shadowToNative[16], toonColor[4], lightSpecular[4], lighting[4];
        float fxAmbient[4], fxEmissive[4], fxLightDiffuse[4], fxLightAmbient[4];
        uint32_t objectVertexBase, hasFxToonColor, hasFxMaterialColors, halfTransparentModel;
        float fxToonColor[4];
        float fxMaterialColors[4][4];
        float fxViewLightDirection[4];
        float fxFixedWorld[16], fxFixedView[16], fxFixedProjection[16], fxWorldLightDirection[4];
        float sphereMultiply[4], sphereAdd[4];
    };
    static constexpr unsigned constantStride = (sizeof(Constants) + 255) & ~255u;
    static_assert(offsetof(Constants, fxAmbient) == 38 * 16);
    static_assert(offsetof(Constants, objectVertexBase) == 42 * 16);
    static_assert(offsetof(Constants, fxToonColor) == 43 * 16);
    static_assert(offsetof(Constants, fxMaterialColors) == 44 * 16);
    static_assert(offsetof(Constants, fxViewLightDirection) == 48 * 16);
    static_assert(offsetof(Constants, fxFixedWorld) == 49 * 16);
    static_assert(offsetof(Constants, fxFixedView) == 53 * 16);
    static_assert(offsetof(Constants, fxFixedProjection) == 57 * 16);
    static_assert(offsetof(Constants, fxWorldLightDirection) == 61 * 16);
    static_assert(offsetof(Constants, halfTransparentModel) == 42 * 16 + 12);
    static_assert(offsetof(Constants, sphereMultiply) == 62 * 16);
    static_assert(offsetof(Constants, sphereAdd) == 63 * 16);
    static_assert(sizeof(gpu::Vertex) == 192 && offsetof(gpu::Vertex, position) == 0 &&
        offsetof(gpu::Vertex, normal) == 16, "native material source vertex layout");
    static_assert(constantStride == 1024);

    D3DLIGHT9 frameLight{};
    D3DMATERIAL9 mmeDeviceMaterial{};
    MmsMmeMaterialColorsV1 mmeEffectColors{};
    struct MmeObjectModulation {
        const void* object = nullptr;
        const void* backing = nullptr;
        MmsDx12TextureModulationV1 retained = neutralModulation;
        MmsDx12MmeTextureModulationV1 sceneModulation{neutralModulation, 0};
        MmsMmeDrawCountsV1 sceneCounts{};
        bool vertexCountCaptured = false;
        MmsMmeMaterialColorsV1 sceneColors{};
        D3DMATERIAL9 sceneFixedMaterial{};
        D3DCOLORVALUE sceneFixedAmbient{};
        uint32_t sceneMode = MMS_DX12_GEOMETRY_OBJECT;
        uint32_t sceneFlags = 0;
        uint64_t sceneColorFrame = UINT64_MAX;
        bool lateAccessoryShader = false;

        void SetOwner(const void* nextObject, const void* nextBacking) noexcept {
            if (object == nextObject && backing == nextBacking) return;
            object = nextObject;
            backing = nextBacking;
            retained = neutralModulation;
            sceneModulation = {neutralModulation, 0};
            sceneCounts = {};
            vertexCountCaptured = false;
            sceneColorFrame = UINT64_MAX;
            lateAccessoryShader = false;
        }
    };
    std::array<MmeObjectModulation, kModelSlotCount + 255> mmeObjectModulation{};
    uint64_t mmeModulationScene = UINT64_MAX;
    MmsDx12TextureModulationV1 mmeShaderModulation{};

    struct GroundShadow {
        D3DMATRIX projection;
        D3DMATERIAL9 model, accessory;
        D3DCOLORVALUE lightAmbient;
        bool blend;
        std::vector<unsigned> accessoryDraws;
        std::vector<unsigned> constantsByDraw;
        std::vector<unsigned> constantSources;

        const D3DMATERIAL9& Material(const Draw& draw) const { return draw.accessory ? accessory : model; }

        MmsDx12GeometryDrawStateV1 DrawState(DXGI_FORMAT depth) const {
            MmsDx12GeometryDrawStateV1 state{};
            std::memcpy(state.worldSuffix, &projection, sizeof(state.worldSuffix));
            state.stencilRef = mms::dx12::GetDepthFormats(depth).hasStencil ? 2 : 0;
            return state;
        }
    };

    static bool GroundProjectionEnabled(MMDApp& app) {
        const float* light = app.LightDirection();
        return app.GroundShadowEnabled() && (app.PlaybackActive() || app.UsesViewportTool()) && light[1] < 0.f &&
            std::all_of(light, light + 3, [](float v) { return std::isfinite(v); });
    }

    static D3DMATERIAL9 ProjectedMaterial(MMDApp& app, bool accessory) {
        if (accessory) {
            const float gray = app.ProjectedShadowAmbientIntensity();
            D3DMATERIAL9 material{};
            material.Diffuse = {gray, gray, gray, .7f};
            material.Ambient = {gray, gray, gray, gray};
            material.Specular.a = 1.f;
            return material;
        }
        auto material = app.ProjectedShadowMaterial();
        material.Diffuse.r = material.Ambient.r;
        material.Diffuse.g = material.Ambient.g;
        material.Diffuse.b = material.Ambient.b;
        return material;
    }

    static bool CastsGroundShadow(MMDApp& app, const mdl::ModelRecord& model,
                                 const mdl::ModelMaterialRecord& material) {
        return model.displayState == 0 && (model.physicsMode != 2 ||
            ((material.flags & 2) && !(material.flags & 0xC0) &&
                (!app.Renderer()->postProcessEnabled || material.edgeSize > 0.f)));
    }

    std::optional<GroundShadow> GroundProjection(MMDApp& app, const D3DMATRIX& view) const {
        if (!GroundProjectionEnabled(app) ||
            std::none_of(draws.begin(), draws.end(), [](const Draw& draw) {
                return draw.count && draw.castsGroundShadow;
            }))
            return std::nullopt;

        d3dx::D3DXMATRIXF inverse{};
        const bool invertible = d3dx::Get().inverse(&inverse, nullptr, reinterpret_cast<const d3dx::D3DXMATRIXF*>(&view)) != nullptr;
        GroundShadow shadow{};
        const float* light = app.LightDirection();
        const float y = std::min(light[1], -.001f);
        shadow.projection._11 = shadow.projection._33 = shadow.projection._44 = 1.f;
        shadow.projection._21 = std::clamp(-light[0] / y, -32.f, 32.f);
        shadow.projection._23 = std::clamp(-light[2] / y, -32.f, 32.f);
        shadow.projection._42 = invertible && inverse.m[3][1] < 0.f ? -.1f : .1f;
        shadow.blend = app.ProjectedShadowBlendEnabled() != 0;
        shadow.lightAmbient = frameLight.Ambient;
        shadow.model = ProjectedMaterial(app, false);
        shadow.accessory = ProjectedMaterial(app, true);
        // Projected materials share lighting by object kind, but their vertex streams start at different offsets.
        std::array<unsigned, kModelSlotCount + 255> objectConstants{};
        shadow.constantsByDraw.resize(draws.size());
        for (unsigned i = 0; i < draws.size(); ++i) {
            const auto& draw = draws[i];
            if (!draw.count || !draw.castsGroundShadow) continue;
            if (draw.accessory && !draw.carrierOnly) shadow.accessoryDraws.push_back(i);
            auto& index = objectConstants[(draw.accessory ? kModelSlotCount : 0) + draw.modelSlot];
            if (!index) {
                shadow.constantSources.push_back(i);
                index = static_cast<unsigned>(shadow.constantSources.size());
            }
            shadow.constantsByDraw[i] = index - 1;
        }
        std::stable_sort(shadow.accessoryDraws.begin(), shadow.accessoryDraws.end(),
            [&](unsigned a, unsigned b) { return draws[a].modelSlot < draws[b].modelSlot; });
        return shadow;
    }

    enum class DrawPhase { EarlyAccessory, ProjectedAccessory, ProjectedModel, Opaque, Transparent, Edge };
    static constexpr DrawPhase drawPhases[]{DrawPhase::EarlyAccessory, DrawPhase::ProjectedAccessory,
        DrawPhase::ProjectedModel, DrawPhase::Opaque, DrawPhase::Transparent, DrawPhase::Edge};

    static bool ProjectedPhase(DrawPhase phase) {
        return phase == DrawPhase::ProjectedAccessory || phase == DrawPhase::ProjectedModel;
    }

    static bool EligibleDraw(const Draw& draw, DrawPhase phase, const GroundShadow* shadow, int accessorySplit) {
        if (!draw.count || draw.carrierOnly) return false;
        if (phase == DrawPhase::Edge) return draw.edge;
        if (ProjectedPhase(phase))
            return shadow && draw.castsGroundShadow && draw.accessory == (phase == DrawPhase::ProjectedAccessory);
        const bool early = shadow && draw.accessory && int(draw.accessoryOrder) < accessorySplit;
        if (phase == DrawPhase::EarlyAccessory) return early;
        return !early && draw.alpha == (phase == DrawPhase::Transparent);
    }

    static void BindFxMaterial(Constants& constants, const D3DMATERIAL9& material) {
        static_assert(sizeof(constants.fxMaterialColors) == offsetof(D3DMATERIAL9, Power));
        constants.hasFxMaterialColors = 1;
        std::memcpy(constants.fxMaterialColors, &material, sizeof(constants.fxMaterialColors));
    }

    // Each solid/wireframe block has two body cull modes, followed by the
    // classic edge, two additive body modes, and the strict-depth edge.
    static constexpr unsigned silhouetteEdgePipeline = 5;
    static unsigned GeometryPipelineIndex(const Draw& draw, bool edge, antialias::OutlineHull hull) {
        if (edge) return hull == antialias::OutlineHull::Silhouette ? silhouetteEdgePipeline : 2;
        return (draw.twoSided ? 1 : 0) + (draw.additive ? 3 : 0);
    }

    void BindFxWorld(Constants& constants, const float* world, const Draw& draw, bool placeAccessory) const {
        constants.fxViewLightDirection[3] = draw.accessory ? 1.f : 0.f;
        constants.fxWorldLightDirection[3] = draw.accessory && placeAccessory ? 1.f : 0.f;
        std::copy_n(world, 16, constants.fxFixedWorld);
        if (draw.accessory && placeAccessory) {
            const auto bone = packed.vertices[draw.vertexBase].bones[0];
            auto* target = reinterpret_cast<d3dx::D3DXMATRIXF*>(constants.fxFixedWorld);
            d3dx::Get().multiply(target, reinterpret_cast<const d3dx::D3DXMATRIXF*>(packed.bones[bone].matrix), target);
        }
    }

    void UploadGroundConstants(ComPtr<ID3D12Resource>& buffer, Constants value, const GroundShadow& shadow) {
        const auto multiply = [&](float* matrix) {
            auto* target = reinterpret_cast<d3dx::D3DXMATRIXF*>(matrix);
            d3dx::Get().multiply(target, reinterpret_cast<const d3dx::D3DXMATRIXF*>(&shadow.projection), target);
        };
        multiply(value.wvp);
        multiply(value.wv);
        multiply(value.motionWvp);
        multiply(value.previousWvp);
        multiply(value.previousWv);
        multiply(value.fxFixedWorld);
        std::array<float, 16> fixedWorld;
        std::copy_n(value.fxFixedWorld, 16, fixedWorld.begin());
        value.flags[1] = 0.f;
        std::fill_n(value.fxLightDiffuse, 3, 0.f);
        std::vector<uint8_t> upload(shadow.constantSources.size() * constantStride);
        for (size_t i = 0; i < shadow.constantSources.size(); ++i) {
            const auto& draw = draws[shadow.constantSources[i]];
            const auto& material = draw.accessory ? shadow.accessory : shadow.model;
            BindFxWorld(value, fixedWorld.data(), draw, true);
            BindFxMaterial(value, material);
            value.flags[0] = draw.accessory ? 3.f : 2.f;
            value.objectVertexBase = draw.vertexBase;
            std::copy_n(&material.Diffuse.r, 4, value.materialAmbient);
            std::copy_n(&material.Ambient.r, 4, value.fxAmbient);
            std::copy_n(&material.Emissive.r, 4, value.fxEmissive);
            std::copy_n(&material.Specular.r, 3, value.specular);
            value.specular[3] = material.Power;
            value.lighting[3] = material.Specular.a;
            std::memcpy(upload.data() + i * constantStride, &value, sizeof(value));
        }
        Upload(buffer, upload.data(), upload.size());
    }

    Constants GeometryConstants(MMDApp& app, const D3DMATRIX& wvp, const D3DMATRIX& wv,
                                const float* world, const float* view, const float* projection,
                                unsigned targetWidth, unsigned targetHeight, bool selfShadow) const {
        Constants value{};
        std::memcpy(value.wvp, &wvp, sizeof(wvp));
        std::memcpy(value.wv, &wv, sizeof(wv));
        std::copy_n(app.LightDirection(), 3, value.light);
        std::copy_n(&app.SceneLight().Ambient.r, 3, value.lightColor);
        std::copy_n(&frameLight.Specular.r, 3, value.lightSpecular);
        std::copy_n(&frameLight.Diffuse.r, 3, value.fxLightDiffuse);
        std::copy_n(&frameLight.Ambient.r, 3, value.fxLightAmbient);
        value.fxLightDiffuse[3] = value.fxLightAmbient[3] = 1.f;
        const auto& direction = frameLight.Direction;
        std::copy_n(&direction.x, 3, value.fxWorldLightDirection);
        for (unsigned axis = 0; axis < 3; ++axis)
            value.fxViewLightDirection[axis] = direction.x * view[axis] +
                direction.y * view[4 + axis] + direction.z * view[8 + axis];
        std::copy_n(world, 16, value.fxFixedWorld);
        std::copy_n(view, 16, value.fxFixedView);
        std::copy_n(projection, 16, value.fxFixedProjection);
        std::memcpy(value.shadowProjection, shadowProjection.data(), sizeof(value.shadowProjection));
        std::memcpy(value.shadowToNative, shadowToNative.data(), sizeof(value.shadowToNative));
        value.lighting[0] = selfShadow ? 1.f : 0.f;
        value.lighting[2] = app.SelfShadowMode() == 2 ? 1.f : 0.f;
        value.lighting[3] = app.ShadowFilterEnhanced() ? 1.f : 0.f;
        value.outlineViewport[0] = targetWidth * .5f;
        value.outlineViewport[1] = targetHeight * .5f;
        if (app.antialiasing.outlineHull == antialias::OutlineHull::Silhouette) {
            value.outlineViewport[2] = 1.f;
            value.outlineViewport[3] = app.antialiasing.outlinePushBack;
        }
        std::memcpy(value.previousWvp, &wvp, sizeof(wvp));
        std::memcpy(value.motionWvp, &wvp, sizeof(wvp));
        std::memcpy(value.previousWv, &wv, sizeof(wv));
        return value;
    }

    void UploadGeometryConstants(ComPtr<ID3D12Resource>& buffer, Constants value) {
        constexpr size_t perDraw = 2 * constantStride;
        std::array<float, 16> fixedWorld;
        std::copy_n(value.fxFixedWorld, 16, fixedWorld.begin());
        const auto bindLight = [&](Constants& target, bool accessory, bool fixedModel) {
            const auto& diffuse = frameLight.Diffuse;
            const auto& ambient = frameLight.Ambient;
            const float dim = accessory ? .3f : 0.f;
            const float rgb[]{diffuse.r, diffuse.g, diffuse.b};
            const float ambientRgb[]{ambient.r, ambient.g, ambient.b};
            for (unsigned channel = 0; channel < 3; ++channel) {
                target.fxLightDiffuse[channel] = accessory ? 1.f : fixedModel ? 0.f : rgb[channel];
                target.fxLightAmbient[channel] = ambientRgb[channel] - dim;
            }
        };
        std::vector<unsigned char> constants(draws.size() * perDraw);
        for (size_t i = 0; i < draws.size(); ++i) {
            const auto& draw = draws[i];
            bindLight(value, draw.accessory, draw.fixedModelLight);
            BindFxWorld(value, fixedWorld.data(), draw, !draw.mmeShaderMaterial);
            std::memcpy(value.materialAmbient, draw.materialAmbient, sizeof(value.materialAmbient));
            std::memcpy(value.emissive, draw.emissive, sizeof(value.emissive));
            std::memcpy(value.specular, draw.specular, sizeof(value.specular));
            std::memcpy(value.toonColor, draw.toonColor, sizeof(value.toonColor));
            value.hasFxToonColor = 1;
            std::memcpy(value.fxToonColor, draw.fxToonColor, sizeof(value.fxToonColor));
            std::memcpy(value.fxAmbient, draw.fxAmbient, sizeof(value.fxAmbient));
            std::memcpy(value.fxEmissive, draw.fxEmissive, sizeof(value.fxEmissive));
            BindFxMaterial(value, draw.fxMaterial);
            value.lighting[1] = draw.receivesShadow ? 1.f : 0.f;
            value.flags[0] = 0.f;
            value.flags[1] = float(draw.sphereMode);
            value.objectVertexBase = draw.vertexBase;
            value.halfTransparentModel = draw.halfTransparentModel;
            const auto& tint = draw.mmeShaderMaterial ? draw.modulation : neutralModulation;
            std::copy_n(tint.values[MMS_DX12_SPHERE_TEXTURE_MULTIPLY], 4, value.sphereMultiply);
            std::copy_n(tint.values[MMS_DX12_SPHERE_TEXTURE_ADD], 4, value.sphereAdd);
            std::memcpy(constants.data() + i * perDraw, &value, sizeof(value));
            if (draw.edge) {
                auto edge = value;
                bindLight(edge, false, false);
                D3DMATERIAL9 outline{};
                outline.Diffuse.a = outline.Ambient.a = 1.f;
                BindFxMaterial(edge, outline);
                edge.flags[0] = 1.f;
                edge.flags[1] = 0.f;
                std::fill_n(edge.materialAmbient, 3, 0.f);
                std::fill_n(edge.fxAmbient, 3, 0.f);
                edge.materialAmbient[3] = edge.fxAmbient[3] = 1.f;
                std::fill(std::begin(edge.emissive), std::end(edge.emissive), 0.f);
                std::fill(std::begin(edge.fxEmissive), std::end(edge.fxEmissive), 0.f);
                std::fill(std::begin(edge.specular), std::end(edge.specular), 0.f);
                std::memcpy(constants.data() + i * perDraw + constantStride, &edge, sizeof(edge));
            }
        }
        Upload(buffer, constants.data(), constants.size());
    }

    void ReadEdgeColor(MMDApp& app, Draw& draw, const mdl::ModelMaterialRecord& material, bool pmx,
                       bool effectFrame) const {
        if (effectFrame) {
            if (pmx && app.Renderer()->postProcessEnabled) {
                std::copy_n(material.edgeColor, 4, draw.fxEdgeColor);
            } else {
                draw.fxEdgeColor[0] = app.ModelOutlineColorRed() * (1.f / 256.f);
                draw.fxEdgeColor[1] = app.ModelOutlineColorGreen() * (1.f / 256.f);
                draw.fxEdgeColor[2] = app.ModelOutlineColorBlue() * (1.f / 256.f);
                draw.fxEdgeColor[3] = 1.f;
            }
            return;
        }
        ReadPackedVertexColor(draw, draw.fxEdgeColor);
    }

    MmsMmeMaterialColorsV1 ComposeMmeBodyColors(MMDApp& app, D3DMATERIAL9 material,
                                                bool accessory, bool shader, const float* ambient) const {
        auto light = frameLight;
        light.Diffuse = {};
        if (accessory) {
            light.Diffuse = {10.f, 10.f, 10.f, light.Diffuse.a};
            light.Ambient.r -= .3f;
            light.Ambient.g -= .3f;
            light.Ambient.b -= .3f;
        }
        if (!shader) return ComposeMmeFixedColors(material, light, accessory);

        const auto diffuse = material.Diffuse;
        if (!accessory) material.Diffuse = {ambient[0], ambient[1], ambient[2], diffuse.a};
        auto colors = ComposeMmeFixedColors(material, light, accessory);
        if (accessory) {
            for (unsigned i = 0; i < 3; ++i) colors.egColor[i] *= app.ProjectedShadowAmbientIntensity();
            colors.difColor[0] = diffuse.r * light.Ambient.r;
            colors.difColor[1] = diffuse.g * light.Ambient.g;
            colors.difColor[2] = diffuse.b * light.Ambient.b;
        } else {
            std::copy_n(&diffuse.r, 4, colors.difColor);
        }
        return colors;
    }

    void CaptureCarrierFixedState(MmeObjectModulation& cache, uint32_t mode, const D3DMATERIAL9& material,
                                  bool accessory) const noexcept {
        cache.sceneMode = mode;
        cache.sceneFixedMaterial = material;
        auto light = frameLight.Ambient;
        if (accessory && mode <= MMS_DX12_GEOMETRY_OBJECT_SS) {
            light.r -= .3f;
            light.g -= .3f;
            light.b -= .3f;
        }
        cache.sceneFixedAmbient = light;
    }

    MmsMmeMaterialColorsV1 ReadMmeMaterialColors(MMDApp& app, const Draw& draw, uint32_t mode,
                                                const GroundShadow* shadow) {
        if (mode == MMS_DX12_GEOMETRY_ZPLOT) return mmeEffectColors;
        auto light = frameLight;
        light.Diffuse = {};
        if (shadow) {
            mmeDeviceMaterial = shadow->Material(draw);
            return ComposeMmeFixedColors(mmeDeviceMaterial, light, draw.accessory);
        }
        if (mode == MMS_DX12_GEOMETRY_EDGE) {
            if (!draw.mmeShaderOutline) return ComposeMmeFixedColors(mmeDeviceMaterial, light, false);
            std::copy_n(draw.fxEdgeColor, 4, mmeEffectColors.egColor);
            return mmeEffectColors;
        }
        auto material = draw.fxMaterial;
        if (draw.accessory) {
            // DIFFUSE scales RGB, while the named parameters use the raw material.
            material.Diffuse = {draw.materialAmbient[0], draw.materialAmbient[1],
                                draw.materialAmbient[2], draw.materialAmbient[3]};
        }
        if (draw.accessory || !draw.mmeShaderMaterial) mmeDeviceMaterial = material;
        const auto colors = ComposeMmeBodyColors(app, material, draw.accessory, draw.mmeShaderMaterial, draw.materialAmbient);
        if (draw.mmeShaderMaterial) mmeEffectColors = colors;
        return colors;
    }

    MmsDx12MmeTextureModulationV1 CaptureMmeModulation(const Draw& draw, uint32_t mode) noexcept {
        const bool body = mode <= MMS_DX12_GEOMETRY_OBJECT_SS;
        const bool shader = mode == MMS_DX12_GEOMETRY_ZPLOT ||
            (mode == MMS_DX12_GEOMETRY_EDGE && draw.mmeShaderOutline) || (body && draw.mmeShaderMaterial);
        // The stock model body writes the host FX globals. Shadow depth,
        // outlines and accessories can observe them without changing them.
        if (body && shader && !draw.accessory) mmeShaderModulation = draw.modulation;
        auto& object = mmeObjectModulation[(draw.accessory ? kModelSlotCount : 0u) + draw.modelSlot];
        if (shader) object.retained = mmeShaderModulation;
        return {object.retained, shader && !draw.accessory};
    }

    void ReadPackedVertexColor(const Draw& draw, float (&color)[4]) const {
        // The fixed-function MME binder takes the first referenced vertex's packed diffuse bytes.
        std::fill_n(color, 4, 0.f);
        if (draw.first >= indices.size() || indices[draw.first] >= packed.vertices.size()) return;
        const auto materialIndex = packed.vertices[indices[draw.first]].material;
        if (materialIndex >= packed.materials.size()) return;
        const auto& packedMaterial = packed.materials[materialIndex];
        if (packedMaterial.pmd) {
            color[3] = 1.f;
            return;
        }
        const auto channel = [](float value) {
            const float scaled = value * 255.f;
            return scaled >= -2147483648.f && scaled < 2147483648.f ?
                (static_cast<uint32_t>(static_cast<int32_t>(scaled)) & 255u) * (1.f / 255.f) : 0.f;
        };
        color[0] = channel(packedMaterial.edgeColor[2]);
        color[1] = channel(packedMaterial.edgeColor[1]);
        color[2] = channel(packedMaterial.edgeColor[0]);
        color[3] = packedMaterial.opaqueEdge ? 1.f : channel(packedMaterial.edgeColor[3]);
    }

    void ReadGroundShadowColor(const Draw& draw, const GroundShadow& shadow, float (&color)[4]) const {
        const auto& material = shadow.Material(draw);
        if (!draw.accessory) ReadPackedVertexColor(draw, color);
        color[0] = material.Ambient.r * shadow.lightAmbient.r;
        color[1] = material.Ambient.g * shadow.lightAmbient.g;
        color[2] = material.Ambient.b * shadow.lightAmbient.b;
        color[3] = draw.accessory ? material.Diffuse.a : color[3] * .65f;
    }

    ~Native() {
        try {WaitAll();}catch(...){}
        plugins::RetireDx12Postprocess(generation);
        if (videoExportLease) plugins::EndDx12VideoExport(generation);
        else if (pluginUsed) plugins::RetireDx12Viewport(generation);
        if (auto* device = Device(); device && FAILED(device->GetDeviceRemovedReason())) {
            // D3D12CreateDevice cannot replace an adapter's removed device while references remain.
            skinning::RetireD3D12Device(device);
        }
        swap.Reset();
        if(window)DestroyWindow(window);
        if(presentationWindow)DestroyWindow(presentationWindow);
        if(event)CloseHandle(event);
    }
    ID3D12Device* Device(){return skin.Device();}
    void Wait(UINT64 value) {
        Check12(WaitD3D12Fence(Device(), fence.Get(), value, event, 10000), "native graphics fence");
    }
    void WaitAll(){
        for(auto& f:frames)Wait(f.done);
        if(fence&&skin.Queue()){
            Check12(skin.Queue()->Signal(fence.Get(),++sequence),"native queue drain");
            Wait(sequence);
        }
    }
    // Another renderer (recording/floating/fullscreen or a bake capture) owns
    // the main window while this preview is parked. Keep the device, pipelines
    // and uploaded textures: hiding the child windows is enough to reveal the
    // D3D9 fallback, and the next eligible frame resumes without rebuilding.
    void SuspendPresentation() {
        if (presentationSuspended) return;
        try { WaitAll(); } catch (...) {}
        if (window) ShowWindow(window, SW_HIDE);
        if (presentationWindow) ShowWindow(presentationWindow, SW_HIDE);
        presentationSuspended = true;
    }
    void ResumePresentation() {
        if (!presentationSuspended) return;
        presentationSuspended = false;
        aaSamples = 0;
        viewportScene.valid = false;
        if (window) ShowWindow(window, SW_SHOWNOACTIVATE);
        if (presentationWindow) ShowWindow(presentationWindow, SW_SHOWNOACTIVATE);
    }
    void QuiescePostprocess() noexcept {
        if (std::none_of(frames.begin(), frames.end(), [](const auto& frame) { return !frame.postprocessLists.empty(); }))
            return;
        try { WaitAll(); } catch (...) {}
        plugins::RetireDx12Postprocess(generation);
    }
    bool Buffer(ComPtr<ID3D12Resource>& r,UINT64 bytes,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES state,
                D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE) {
        if(r&&r->GetDesc().Width>=bytes)return false;
        r.Reset();D3D12_HEAP_PROPERTIES h{};h.Type=heap;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=(bytes+65535)&~UINT64(65535);
        d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
        Check12(Device()->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&d,state,nullptr,IID_PPV_ARGS(&r)),"native buffer");return true;
    }
    void Upload(ComPtr<ID3D12Resource>& r,const void* data,size_t bytes) {
        Buffer(r,bytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped;D3D12_RANGE range{0,0};Check12(r->Map(0,&range,&mapped),"native upload map");
        memcpy(mapped,data,bytes);D3D12_RANGE written{0,bytes};r->Unmap(0,&written);
    }
    void Root(D3D12_ROOT_PARAMETER* parameters,UINT count,ComPtr<ID3D12RootSignature>& root,
              D3D12_STATIC_SAMPLER_DESC* samplers=nullptr,UINT samplerCount=0,
              D3D12_ROOT_SIGNATURE_FLAGS flags=D3D12_ROOT_SIGNATURE_FLAG_NONE) {
        D3D12_ROOT_SIGNATURE_DESC d{};d.NumParameters=count;d.pParameters=parameters;
        d.NumStaticSamplers=samplerCount;d.pStaticSamplers=samplers;d.Flags=flags;
        ComPtr<ID3DBlob> code,error;Check12(graphics_runtime::SerializeRootSignature(&d,D3D_ROOT_SIGNATURE_VERSION_1,&code,&error),"native root serialize");
        Check12(Device()->CreateRootSignature(0,code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&root)),"native root");
    }
#include "d3d12_native_aa.inc"
#include "d3d12_native_shadow.inc"
#include "d3d12_native_hud.inc"
    void Initialize(HWND parent,bool validation) {
        captureEnabled=validation;
        // The preview runs on this run's actual main-render adapter (the
        // frozen processor policy).  Without a valid hardware LUID - the main
        // device failed, runs on the software rasterizer, or has no verified
        // LUID - the preview must NOT fall back to the compute default: that
        // would silently pick another GPU.  Throw the explicit reason and let
        // RenderD3D12Native keep the existing D3D9 fallback.
        const processor::ResolvedInfo& renderer=processor::ActualRenderer();
        if(!cpuRequested && renderer.failed)
            throw std::runtime_error("native preview unavailable: the main render device failed to be created");
        if(!cpuRequested && renderer.softwareDevice)
            throw std::runtime_error("native preview unavailable: the main render device is the software rasterizer");
        if(!cpuRequested && renderer.adapterId==0)
            throw std::runtime_error("native preview unavailable: the main render device has no verified LUID");
        if(!skin.Initialize(validation, cpuRequested ? gpu::kWarpAdapterId : renderer.adapterId))
            throw std::runtime_error(skin.Error());
        D3D12_FEATURE_DATA_D3D12_OPTIONS19 options19{};
        anisoPointMipSupported = SUCCEEDED(Device()->CheckFeatureSupport(
            D3D12_FEATURE_D3D12_OPTIONS19, &options19, sizeof(options19))) && options19.AnisoFilterWithPointMipSupported;
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 features{};
        const HRESULT options = Device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &features, sizeof(features));
        raytracingTier = SUCCEEDED(options) ? static_cast<uint32_t>(features.RaytracingTier) : 0u;
        runtime_log::Trace("DX12 viewport generation=%llu adapter=%ls raytracingTier=%u optionsHr=0x%08lX",
            static_cast<unsigned long long>(generation), skin.AdapterName(),
            static_cast<unsigned>(features.RaytracingTier), options);
        Check12(Device()->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"native fence");
        event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event)throw std::runtime_error("native event");
        if (parent) {
        WNDCLASSW wc{};
        wc.lpfnWndProc=NativeWindow;
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=viewport_presentation_windows::kNativeBackground;
        wc.hbrBackground=static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        RegisterClassW(&wc);
        presentationWindow=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,nullptr,
            WS_CHILD|WS_CLIPSIBLINGS,0,0,1,1,parent,nullptr,wc.hInstance,nullptr);
        if(!presentationWindow)throw std::runtime_error("native presentation window");
        wc.lpszClassName=viewport_presentation_windows::kNativeScene;
        wc.hbrBackground=nullptr;
        RegisterClassW(&wc);
        window=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"D3D12",
            WS_CHILD,0,0,1,1,parent,nullptr,wc.hInstance,nullptr);
        if(!window)throw std::runtime_error("native viewport window");
        ComPtr<IDXGIFactory4> factory;Check12(graphics_runtime::CreateFactory2(0,IID_PPV_ARGS(&factory)),"native factory");
        DXGI_SWAP_CHAIN_DESC1 sd{};sd.Width=1;sd.Height=1;sd.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count=1;sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=3;sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> first;Check12(factory->CreateSwapChainForHwnd(skin.Queue(),window,&sd,nullptr,nullptr,&first),"native swapchain");
        Check12(first.As(&swap),"native swapchain3");factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER);
        }
        // RTV slots: 0-2 scene colours, 3-5 scene multisample colours,
        // 6-8 swap-chain buffers, 9 null, 10 HUD target, 11-13 shadow ZPlot
        // targets, 14 multisample null.
        D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=15;
        Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtvs)),"native RTV heap");
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;hd.NumDescriptors=9;Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&dsvs)),"native DSV heap");
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=ScriptDescriptorStart+ScriptDescriptorsPerFrame*3;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&srvs)),"native SRV heap");
        srvs->SetName(L"MMS native geometry SRV heap");
        rtvStep=Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_RENDER_TARGET_VIEW_DESC nullRtv{};
        nullRtv.Format=DXGI_FORMAT_R8G8B8A8_UNORM;nullRtv.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
        Device()->CreateRenderTargetView(nullptr, &nullRtv, NullColorView(1));
        nullRtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
        Device()->CreateRenderTargetView(nullptr, &nullRtv, NullColorView(2));
        srvStep=Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_SHADER_RESOURCE_VIEW_DESC nullShadow{};
        nullShadow.Format = DXGI_FORMAT_R32_FLOAT;
        nullShadow.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        nullShadow.Texture2D.MipLevels = 1;
        nullShadow.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        auto nullShadowHandle = srvs->GetCPUDescriptorHandleForHeapStart();
        nullShadowHandle.ptr += size_t(NullShadowSrv) * srvStep;
        Device()->CreateShaderResourceView(nullptr, &nullShadow, nullShadowHandle);
        D3D12_ROOT_PARAMETER rp[16]{};rp[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,1,0,0};
        rp[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;rp[2].DescriptorTable={1,&range};
        constexpr D3D12_FILTER filters[] = {
            D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_FILTER_MIN_MAG_MIP_POINT,
            D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR, D3D12_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT,
            D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR, D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT,
            D3D12_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR, D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT};
        samplerStep = Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        for (unsigned i = 0; i < defaultSamplers.size(); ++i) {
            auto& s = defaultSamplers[i];
            s.Filter = filters[i / 2];
            s.AddressU = s.AddressV = s.AddressW = i & 1 ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            s.MaxLOD = D3D12_FLOAT32_MAX;
            s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            s.MaxAnisotropy = 1;
        }
        rp[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;rp[3].Descriptor.ShaderRegister=4;
        D3D12_DESCRIPTOR_RANGE shadowRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,5,0,0};
        rp[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;rp[4].DescriptorTable={1,&shadowRange};
        rp[5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;rp[5].Descriptor.ShaderRegister=6;
        rp[6].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[6].Constants={2,0,MMS_DX12_GEOMETRY_SCRIPT_WORDS};
        D3D12_DESCRIPTOR_RANGE scriptRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,MMS_DX12_GEOMETRY_EXTENDED_INPUTS,7,0,0};
        rp[7].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rp[7].DescriptorTable={1,&scriptRange};
        rp[8].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[8].Constants={3,0,4};
        for (unsigned i = 0; i < 2; ++i) {
            rp[9 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            rp[9 + i].Descriptor.ShaderRegister = 1;
            rp[9 + i].ShaderVisibility = i ? D3D12_SHADER_VISIBILITY_PIXEL : D3D12_SHADER_VISIBILITY_VERTEX;
        }
        rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        rp[11] = rp[1];
        rp[11].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_DESCRIPTOR_RANGE samplerRange{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,MMS_DX12_GEOMETRY_SAMPLERS,0,0,0};
        for (unsigned stage = 0; stage < 2; ++stage) {
            rp[12 + stage].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            rp[12 + stage].DescriptorTable = {1, &samplerRange};
            rp[12 + stage].ShaderVisibility = rp[9 + stage].ShaderVisibility;
        }
        const D3D12_DESCRIPTOR_RANGE mipSource{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 63, 0, 0};
        rp[14].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rp[14].DescriptorTable = {1, &mipSource};
        rp[14].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        rp[15].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[15].Descriptor = {MMS_DX12_MATERIAL_SOURCE_VERTEX_REGISTER, 0};
        rp[15].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        Root(rp,static_cast<UINT>(std::size(rp)),drawRoot,nullptr,0,D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT);
        drawVertexShader=Compile(kNativeShader,"vs","vs_5_1");
        drawPixelShader=Compile(kNativeShader,"ps","ps_5_1");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=drawRoot.Get();
        p.VS={drawVertexShader->GetBufferPointer(),drawVertexShader->GetBufferSize()};
        p.PS={drawPixelShader->GetBufferPointer(),drawPixelShader->GetBufferSize()};
        p.SampleMask=UINT_MAX;p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.NumRenderTargets=1;p.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;p.DSVFormat=DXGI_FORMAT_D32_FLOAT;p.SampleDesc.Count=1;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.DepthClipEnable=TRUE;
        // The D3D9 model path culls counter-clockwise faces; keep clockwise
        // fronts for model bodies, and cull those fronts for expanded outlines.
        p.RasterizerState.FrontCounterClockwise=FALSE;
        p.DepthStencilState.DepthEnable=TRUE;p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
        p.DepthStencilState.StencilReadMask=p.DepthStencilState.StencilWriteMask=255;
        p.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        p.DepthStencilState.BackFace=p.DepthStencilState.FrontFace;
        auto& blend=p.BlendState.RenderTarget[0];blend.BlendEnable=TRUE;blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;
        blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOp=D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha=D3D12_BLEND_ONE;blend.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        for(unsigned mode=0;mode<5;++mode) {
            p.SampleDesc.Count=mode==4?1:1u<<mode;
            p.NumRenderTargets=mode==4?3:1;p.RTVFormats[1]=mode==4?DXGI_FORMAT_R32G32B32A32_FLOAT:DXGI_FORMAT_UNKNOWN;
            p.RTVFormats[2]=mode==4?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_UNKNOWN;
            p.BlendState.IndependentBlendEnable=TRUE;p.BlendState.RenderTarget[1].RenderTargetWriteMask=15;
            auto& outlineBlend=p.BlendState.RenderTarget[2];
            outlineBlend=blend;
            outlineBlend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
            outlineBlend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_RED;
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{p.RTVFormats[0],p.SampleDesc.Count,D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE,0};
            if(mode && (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&quality,sizeof quality))||!quality.NumQualityLevels))continue;
            quality.Format=DXGI_FORMAT_D32_FLOAT;
            if(mode && (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&quality,sizeof quality))||!quality.NumQualityLevels))continue;
        for(unsigned i=0;i<12;++i){p.RasterizerState.CullMode=(i%3)==0?D3D12_CULL_MODE_BACK:(i%3)==1?D3D12_CULL_MODE_NONE:D3D12_CULL_MODE_FRONT;
            p.RasterizerState.FillMode=i>=6?D3D12_FILL_MODE_WIREFRAME:D3D12_FILL_MODE_SOLID;
            const bool silhouette = i % 6 == silhouetteEdgePipeline;
            p.DepthStencilState.DepthFunc = silhouette ? D3D12_COMPARISON_FUNC_LESS : D3D12_COMPARISON_FUNC_LESS_EQUAL;
            blend.DestBlend=(i%6)>=3 && !silhouette?D3D12_BLEND_ONE:D3D12_BLEND_INV_SRC_ALPHA;
            Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&drawPso[mode*12+i])),"native graphics PSO");
            drawPipelines[mode*12+i] = p;}
        }
        p.SampleDesc.Count=1;p.NumRenderTargets=1;p.RTVFormats[1]=p.RTVFormats[2]=DXGI_FORMAT_UNKNOWN;
        D3D12_ROOT_PARAMETER gridParameters[2]{};
        gridParameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        gridParameters[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        gridParameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        gridParameters[1].Constants.Num32BitValues=16;
        gridParameters[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        Root(gridParameters,2,gridRoot);
        gridVertexShader=Compile(kGroundGridShader,"vs","vs_5_1");
        gridPixelShader=Compile(kGroundGridShader,"ps","ps_5_1");
        p.pRootSignature=gridRoot.Get();
        p.VS={gridVertexShader->GetBufferPointer(),gridVertexShader->GetBufferSize()};
        p.PS={gridPixelShader->GetBufferPointer(),gridPixelShader->GetBufferSize()};
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
        blend.BlendEnable=FALSE;
        p.BlendState.RenderTarget[2].RenderTargetWriteMask=0;
        gridPipeline = p;
        for(unsigned mode=0;mode<5;++mode)if(drawPso[mode*12]) {
            p.SampleDesc.Count=mode==4?1:1u<<mode;
            p.NumRenderTargets=mode==4?3:1;p.RTVFormats[1]=mode==4?DXGI_FORMAT_R32G32B32A32_FLOAT:DXGI_FORMAT_UNKNOWN;
            p.RTVFormats[2]=mode==4?DXGI_FORMAT_R8_UNORM:DXGI_FORMAT_UNKNOWN;
            Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&gridPso[mode])),"native ground grid PSO");
        }
        Upload(gridVertices,kGroundGrid.data(),sizeof(kGroundGrid));
        for(auto& f:frames){Check12(Device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&f.allocator)),"native allocator");
            Check12(Device()->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,f.allocator.Get(),nullptr,IID_PPV_ARGS(&f.list)),"native commands");
            Check12(f.list->Close(),"native initial close");}
    }
    bool CanMeasureClassicTransfer(IDirect3DDevice9* assetDevice) {
        const auto luid = Device()->GetAdapterLuid();
        const auto id = (uint64_t(uint32_t(luid.HighPart)) << 32) | luid.LowPart;
        const auto& renderer = processor::ActualRenderer();
        return assetDevice && !cpuRequested && !LegacyMmeLoaded() && id == renderer.adapterId && !renderer.failed &&
            !renderer.softwareDevice;
    }
    MmsResult ReadClassicDepthTransfer(DXGI_FORMAT format, DXGI_SAMPLE_DESC samples, MmsDx12DepthTransferV1* out) {
        if (!CanMeasureClassicTransfer(measuredAssetDevice)) return MMS_E_NOT_READY;
        if (samples.Count != 2 && samples.Count != 4 && samples.Count != 8) return MMS_E_UNSUPPORTED;
        D3DFORMAT classicFormat;
        switch (format) {
        case DXGI_FORMAT_D16_UNORM: classicFormat = D3DFMT_D16; break;
        case DXGI_FORMAT_D24_UNORM_S8_UINT: classicFormat = D3DFMT_D24S8; break;
        case DXGI_FORMAT_D32_FLOAT: classicFormat = D3DFMT_D32F_LOCKABLE; break;
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: classicFormat = D3DFMT_D24FS8; break;
        default: return MMS_E_UNSUPPORTED;
        }
        const auto key = std::make_tuple(format, samples.Count, samples.Quality);
        auto found = depthTransferModes.find(key);
        if (found == depthTransferModes.end()) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS caps{format, samples.Count, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE};
            if (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &caps, sizeof(caps))) ||
                samples.Quality >= caps.NumQualityLevels) return MMS_E_UNSUPPORTED;
            MmsDx12DepthTransferV1 policy{{sizeof(MmsDx12DepthTransferV1), 1, 0}};
            const bool measured = classic_msaa::MeasureDepthTransfer(measuredAssetDevice, processor::ActualRenderer().adapterOrdinal,
                classicFormat, static_cast<D3DMULTISAMPLE_TYPE>(samples.Count), samples.Quality, policy);
            found = depthTransferModes.emplace(key, measured ? std::optional{policy} : std::nullopt).first;
            runtime_log::Trace("DX12 depth transfer format=%u samples=%u quality=%u measured=%d expand=%u/%u resolve=%u[%u]/%u[%u]",
                static_cast<unsigned>(format), samples.Count, samples.Quality, measured, policy.depthExpand, policy.stencilExpand,
                policy.depthResolve, policy.depthSample, policy.stencilResolve, policy.stencilSample);
        }
        if (!found->second) return MMS_E_NOT_READY;
        *out = *found->second;
        return MMS_OK;
    }
    bool UseSrgbDisplayResolve(IDirect3DDevice9* assetDevice, unsigned resolveIndex) {
        if (!resolveIndex || !CanMeasureClassicTransfer(assetDevice)) return false;
        const auto& renderer = processor::ActualRenderer();
        auto& mode = displayResolveModes[resolveIndex];
        if (mode.has_value()) return *mode;
        const UINT samples = 1u << resolveIndex;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{DXGI_FORMAT_B8G8R8A8_UNORM_SRGB};
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{support.Format, samples, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
        if (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
            !(support.Support1 & D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE) ||
            FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &quality, sizeof(quality))) ||
            !quality.NumQualityLevels) return false;
        const auto start = std::chrono::steady_clock::now();
        const int midpoint = classic_msaa::MeasureMidpoint(assetDevice, renderer.adapterOrdinal, static_cast<D3DMULTISAMPLE_TYPE>(samples));
        if (midpoint >= 186 && midpoint <= 189) mode = true;
        if (midpoint >= 126 && midpoint <= 129) mode = false;
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
        runtime_log::Trace("DX12 main MSAA resolve luid=%016llx samples=%u midpoint=%d srgb=%d calibrationUs=%lld",
            static_cast<unsigned long long>(renderer.adapterId), samples, midpoint, mode.value_or(false), static_cast<long long>(us));
        return mode.value_or(false);
    }
    void Resize(MMDApp* app, const VideoSampleInput* video) {
        const RECT rect=app->ViewportRect();
        const RECT frame=video ? RECT{} : FramePresentationRect(app);
        auto size=video ? viewport_render_scale::Size{video->width,video->height} :
            viewport_render_scale::PreviewSize(app,app->viewportRender.automatic,app->viewportRender.percent);
        constexpr unsigned cpuPreviewLongEdge = 480;
        if (cpuRequested && !video && app->viewportRender.automatic) {
            const unsigned longest = std::max(size.width, size.height);
            if (longest > cpuPreviewLongEdge) {
                size.width = std::max(1u, unsigned(uint64_t(size.width) * cpuPreviewLongEdge / longest));
                size.height = std::max(1u, unsigned(uint64_t(size.height) * cpuPreviewLongEdge / longest));
            }
        }
        const unsigned w=std::max(1u,size.width),h=std::max(1u,size.height);
        if (!video && (!EqualRect(&frame, &windowFrame) || !EqualRect(&rect, &windowScene))) {
            if(!SetWindowPos(window,HWND_TOP,frame.left,frame.top,
                frame.right-frame.left,frame.bottom-frame.top,SWP_NOACTIVATE) ||
                !SetWindowPos(presentationWindow,window,frame.left,frame.top,
                frame.right-frame.left,frame.bottom-frame.top,SWP_NOACTIVATE))
                throw std::runtime_error("native viewport placement");
            InvalidateRect(presentationWindow,nullptr,TRUE);
            windowFrame=frame;
            windowScene=rect;
        }
        antialias::AcceptNativePresentation(app);
        const auto& aa=app->antialiasing;
        unsigned samples=1;
        if(aa.enabled)switch(aa.algorithm) {
        case antialias::Algorithm::MmdOriginal:samples=aa.originalSamples>=2?aa.originalSamples:4;break;
        case antialias::Algorithm::Msaa2:samples=2;break;
        case antialias::Algorithm::Msaa4:samples=4;break;
        case antialias::Algorithm::Msaa8:samples=8;break;
        default:break;
        }
        sampleIndex=samples>=8?3:samples>=4?2:samples>=2?1:0;
        while(sampleIndex&&!drawPso[sampleIndex*12])--sampleIndex;
        const unsigned dw=unsigned(frame.right-frame.left),dh=unsigned(frame.bottom-frame.top);
        const bool resize = w!=width || h!=height || dw!=displayWidth || dh!=displayHeight || sampleIndex!=allocatedSampleIndex;
        auto* assetDevice = app->Renderer()->device;
        const auto adapterId = processor::ActualRenderer().adapterId;
        const auto reset = classic_msaa::resetGeneration.load(std::memory_order_relaxed);
        if (assetDevice != measuredAssetDevice || adapterId != measuredAdapterId || reset != measuredResetGeneration) {
            measuredAssetDevice = assetDevice;
            measuredAdapterId = adapterId;
            measuredResetGeneration = reset;
            displayResolveModes = {};
            depthTransferModes.clear();
        } else if (!resize) return;
        else {
            for (auto it = depthTransferModes.begin(); it != depthTransferModes.end();) {
                if (!it->second) it = depthTransferModes.erase(it);
                else ++it;
            }
        }
        // Retry an indeterminate measurement only at a target or device boundary.
        const bool srgb = UseSrgbDisplayResolve(assetDevice,sampleIndex);
        if (!resize && srgb == useSrgbResolve) return;
        useSrgbResolve = srgb;
        WaitAll();
        allocatedSampleIndex=sampleIndex;
        aaSamples=0;
        for(auto& f:frames){f.ClearRetained();f.display.Reset();f.color.Reset();f.depth.Reset();f.multisampleColor.Reset();f.resolvedDepth.Reset();f.resolvedDepthSerial=0;}
        resolvedDisplayColor.Reset();
        hudOverlay.Reset();hudResolvedDisplay.Reset();hudOverlayWidth=hudOverlayHeight=hudOverlaySamples=0;
        if (swap) Check12(swap->ResizeBuffers(3,dw,dh,DXGI_FORMAT_B8G8R8A8_UNORM,0),"native resize");
        width=w;height=h;displayWidth=dw;displayHeight=dh;
        for(unsigned i=0;i<3;++i){auto& f=frames[i];
            if (swap) Check12(swap->GetBuffer(i,IID_PPV_ARGS(&f.display)),"native backbuffer");
            D3D12_HEAP_PROPERTIES colorHeap{};colorHeap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC colorDesc{};colorDesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            colorDesc.Width=w;colorDesc.Height=h;colorDesc.DepthOrArraySize=colorDesc.MipLevels=1;
            colorDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;colorDesc.SampleDesc.Count=1;
            colorDesc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            Check12(Device()->CreateCommittedResource(&colorHeap,D3D12_HEAP_FLAG_NONE,&colorDesc,D3D12_RESOURCE_STATE_COMMON,
                nullptr,IID_PPV_ARGS(&f.color)),"native scene color");
            if (f.display) {
                auto displayRtv=rtvs->GetCPUDescriptorHandleForHeapStart();displayRtv.ptr+=(i+6)*rtvStep;
                Device()->CreateRenderTargetView(f.display.Get(),nullptr,displayRtv);
            }
            auto rtv=rtvs->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=i*rtvStep;Device()->CreateRenderTargetView(f.color.Get(),nullptr,rtv);
            D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;d.DepthOrArraySize=1;d.MipLevels=1;
            d.Format=DXGI_FORMAT_R32_TYPELESS;d.SampleDesc.Count=1u<<sampleIndex;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clear{};clear.Format=DXGI_FORMAT_D32_FLOAT;clear.DepthStencil.Depth=1;
            Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_DEPTH_WRITE,&clear,IID_PPV_ARGS(&f.depth)),"native depth");
            auto dsv=dsvs->GetCPUDescriptorHandleForHeapStart();dsv.ptr+=i*Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
            D3D12_DEPTH_STENCIL_VIEW_DESC view{};
            view.Format=DXGI_FORMAT_D32_FLOAT;view.ViewDimension=sampleIndex?D3D12_DSV_DIMENSION_TEXTURE2DMS:D3D12_DSV_DIMENSION_TEXTURE2D;
            Device()->CreateDepthStencilView(f.depth.Get(),&view,dsv);
            if(sampleIndex) {
                if (i == 0 && useSrgbResolve) {
                    auto resolveDesc=colorDesc;
                    resolveDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;resolveDesc.Flags=D3D12_RESOURCE_FLAG_NONE;
                    const HRESULT hr=Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&resolveDesc,D3D12_RESOURCE_STATE_RESOLVE_DEST,
                        nullptr,IID_PPV_ARGS(&resolvedDisplayColor));
                    if (FAILED(hr)) {
                        useSrgbResolve=false;
                        runtime_log::Trace("DX12 main MSAA sRGB target unavailable hr=0x%08lX",hr);
                    }
                }
                // Geometry writes display bytes through an UNORM RTV in both resolve modes.
                d.Format=useSrgbResolve?DXGI_FORMAT_B8G8R8A8_TYPELESS:DXGI_FORMAT_B8G8R8A8_UNORM;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_CLEAR_VALUE colorClear{};colorClear.Format=DXGI_FORMAT_B8G8R8A8_UNORM;colorClear.Color[3]=1;
                Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&colorClear,IID_PPV_ARGS(&f.multisampleColor)),"native multisample color");
                D3D12_RENDER_TARGET_VIEW_DESC msaaView{};
                msaaView.Format=colorClear.Format;msaaView.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2DMS;
                rtv.ptr+=3*rtvStep;Device()->CreateRenderTargetView(f.multisampleColor.Get(),&msaaView,rtv);
            }
        }
    }
    IDirect3DTexture9* FindTexture(MMDApp* app,const wchar_t* path,bool* alpha=nullptr) {
        if(!path||!path[0])return nullptr;
        for(auto& entry:app->Renderer()->resourcePool){auto* name=static_cast<const wchar_t*>(entry.heapBuffer);if(!name)break;
            if(wcscmp(name,path)==0){if(alpha){auto tag=reinterpret_cast<const unsigned char*>(&entry.tag)[3];*alpha=(tag&kTextureAlphaKnown)==0||(tag&kTextureUsesAlpha)!=0;}
                return reinterpret_cast<IDirect3DTexture9*>(entry.comObject);}}
        return nullptr;
    }
    ID3D12Resource* TextureResource(IDirect3DTexture9* source,Frame& frame) {
        auto it=textures.find(source);if(it!=textures.end())return it->second.gpu.Get();
        D3DSURFACE_DESC old{};if(source)Check12(source->GetLevelDesc(0,&old),"native source texture");
        else {old.Width=old.Height=1;old.Format=D3DFMT_A8R8G8B8;}
        DXGI_FORMAT format;
        switch(old.Format){case D3DFMT_A8R8G8B8:format=DXGI_FORMAT_B8G8R8A8_UNORM;break;
        case D3DFMT_X8R8G8B8:format=DXGI_FORMAT_B8G8R8X8_UNORM;break;
        case D3DFMT_DXT1:format=DXGI_FORMAT_BC1_UNORM;break;
        case D3DFMT_DXT3:format=DXGI_FORMAT_BC2_UNORM;break;
        case D3DFMT_DXT5:format=DXGI_FORMAT_BC3_UNORM;break;
        case D3DFMT_A16B16G16R16F:format=DXGI_FORMAT_R16G16B16A16_FLOAT;break;
        case D3DFMT_A32B32G32R32F:format=DXGI_FORMAT_R32G32B32A32_FLOAT;break;
        default:throw std::runtime_error("Native texture format is not yet supported");}
        Texture t;t.source=source;D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=old.Width;d.Height=old.Height;
        UINT levels=source?source->GetLevelCount():1;
        // D3D9 hides automatically generated mip levels from GetLevelCount and
        // LockRect. Rebuild the host's BGRA8 autogen chain in the DX12 upload.
        const bool generate=source && levels==1 && (old.Usage&D3DUSAGE_AUTOGENMIPMAP) &&
            (old.Format==D3DFMT_A8R8G8B8 || old.Format==D3DFMT_X8R8G8B8);
        if(generate)for(UINT size=std::max(old.Width,old.Height);size>1;size/=2)++levels;
        // The hardware viewport shares the material loader's adapter. Its
        // sampler and render target reproduce that adapter's legacy byte rounding.
        const bool hardwareMips = generate && levels > 1 && !cpuRequested &&
            source->GetAutoGenFilterType() == D3DTEXF_LINEAR && mms::dx12::SupportsColorMipmaps(Device(), format);
        const bool cpuMips = generate && !hardwareMips;
        if (hardwareMips) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        d.DepthOrArraySize=1;d.MipLevels=UINT16(levels);d.Format=format;d.SampleDesc.Count=1;
        Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&t.gpu)),"native texture");
        const UINT uploadLevels = hardwareMips ? 1 : levels;
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(uploadLevels);
        std::vector<UINT> rows(uploadLevels);std::vector<UINT64> rowBytes(uploadLevels);UINT64 total;
        Device()->GetCopyableFootprints(&d,0,uploadLevels,0,footprints.data(),rows.data(),rowBytes.data(),&total);
        ComPtr<ID3D12Resource> upload;Buffer(upload,total,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped=nullptr;D3D12_RANGE noRead{0,0};Check12(upload->Map(0,&noRead,&mapped),"native texture upload");
        struct Unmap { ID3D12Resource* resource; ~Unmap(){resource->Unmap(0,nullptr);} } unmap{upload.Get()};
        // Upload memory is optimized for sequential writes. Build the mip
        // chain in ordinary CPU memory, then copy each level to the upload heap.
        auto* uploadCommands = AssetCommands(frame);
        std::vector<unsigned char> previousMip, nextMip;
        if (cpuMips) previousMip.resize(size_t(old.Width) * old.Height * 4);
        for (UINT level = 0; level < uploadLevels; ++level) {
            auto* destination = static_cast<char*>(mapped) + footprints[level].Offset;
            const auto& current = footprints[level].Footprint;
            if (cpuMips && level) {
                const auto& prior = footprints[level - 1].Footprint;
                const size_t pitch = size_t(current.Width) * 4;
                nextMip.resize(pitch * current.Height);
                for (UINT y = 0; y < current.Height; ++y) for (UINT x = 0; x < current.Width; ++x) {
                    const UINT x0 = x * prior.Width / current.Width;
                    const UINT x1 = (x + 1) * prior.Width / current.Width;
                    const UINT y0 = y * prior.Height / current.Height;
                    const UINT y1 = (y + 1) * prior.Height / current.Height;
                    const UINT count = (x1 - x0) * (y1 - y0);
                    unsigned channels[4]{};
                    for (UINT sy = y0; sy < y1; ++sy) for (UINT sx = x0; sx < x1; ++sx)
                        for (UINT c = 0; c < 4; ++c)
                            channels[c] += previousMip[(size_t(sy) * prior.Width + sx) * 4 + c];
                    for (UINT c = 0; c < 4; ++c) {
                        const UINT sum = channels[c];
                        const UINT midpoint = 2 * sum == 255 * count ? 1 : 0;
                        nextMip[y * pitch + x * 4 + c] =
                            static_cast<unsigned char>((2 * sum + count - 1 + midpoint) / (2 * count));
                    }
                }
                for (UINT y = 0; y < current.Height; ++y)
                    memcpy(destination + size_t(y) * current.RowPitch, nextMip.data() + y * pitch, pitch);
                previousMip.swap(nextMip);
            } else {
                D3DLOCKED_RECT locked{};
                DWORD white = 0xffffffff;
                if (source) Check12(source->LockRect(level, &locked, nullptr, D3DLOCK_READONLY), "native texture mip read");
                else { locked.pBits = &white; locked.Pitch = 4; }
                const size_t bytes = static_cast<size_t>(rowBytes[level]);
                for (UINT y = 0; y < rows[level]; ++y) {
                    const auto* row = static_cast<const char*>(locked.pBits) + size_t(y) * locked.Pitch;
                    memcpy(destination + size_t(y) * current.RowPitch, row, bytes);
                    if (cpuMips) memcpy(previousMip.data() + size_t(y) * bytes, row, bytes);
                }
                if (source) source->UnlockRect(level);
            }
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=t.gpu.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;dst.SubresourceIndex=level;
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=footprints[level];
            uploadCommands->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        }
        auto barrier=Barrier(t.gpu.Get(),D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        uploadCommands->ResourceBarrier(1,&barrier);
        if (hardwareMips) RecordAssetColorMips(frame, uploadCommands, t.gpu.Get());
        frame.uploads.push_back(upload);return textures.emplace(source,std::move(t)).first->second.gpu.Get();
    }
    ID3D12Resource* Descriptor(IDirect3DTexture9* texture,Frame& f,unsigned slot) {
        auto* r=TextureResource(texture,f);D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.Format=r->GetDesc().Format;
        d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;d.Texture2D.MipLevels=r->GetDesc().MipLevels;
        auto handle=srvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=size_t(slot)*srvStep;Device()->CreateShaderResourceView(r,&d,handle);
        return texture ? r : nullptr;
    }
    struct MaterialMaps {
        IDirect3DTexture9* diffuse = nullptr;
        IDirect3DTexture9* sphere = nullptr;
        unsigned sphereMode = 0;
        bool diffuseAlpha = false, sphereAlpha = false, screen = false;
    };

    static unsigned PmdSphereMode(const wchar_t* path) {
        const auto* extension = wcsrchr(path, L'.');
        if (!extension) return 0;
        if (!_wcsicmp(extension, L".spa")) return 2;
        if (!_wcsicmp(extension, L".sph")) return 1;
        return 0;
    }

    MaterialMaps ModelMaps(MMDApp& app, const mdl::ModelMaterialRecord& material, bool pmx) {
        MaterialMaps maps;
        // PMD stores a standalone .sph or .spa in its sole texture field.
        if (!pmx && !material.spherePath[0]) {
            const auto mode = PmdSphereMode(material.texturePath);
            if (mode) {
                maps.sphere = FindTexture(&app, material.texturePath, &maps.sphereAlpha);
                maps.sphereMode = maps.sphere ? mode : 0;
                return maps;
            }
        }
        maps.diffuse = FindTexture(&app, material.texturePath, &maps.diffuseAlpha);
        maps.sphere = FindTexture(&app, material.spherePath, &maps.sphereAlpha);
        if (maps.sphere) {
            maps.sphereMode = pmx ? material.sphereMode : std::max(1u, PmdSphereMode(material.spherePath));
        }
        return maps;
    }

    MaterialMaps AccessoryMaps(MMDApp& app, const mdl::AccessoryRecord& accessory, unsigned subset) {
        const auto type = accessory.textureTypes ? accessory.textureTypes[subset] : 0u;
        const auto* path = accessory.texturePaths ?
            reinterpret_cast<const wchar_t*>(accessory.texturePaths[subset]) : L"";
        const auto* spherePath = (type == 1 || type == 2) ? path :
            (accessory.texturePaths && (type == 4 || type == 5)) ? path + 512 : L"";
        MaterialMaps maps;
        maps.screen = type == 3;
        if (type == 0 || type == 4 || type == 5) maps.diffuse = FindTexture(&app, path, &maps.diffuseAlpha);
        maps.sphere = FindTexture(&app, spherePath);
        if (maps.sphere) maps.sphereMode = type == 2 || type == 5 ? 2u : 1u;
        return maps;
    }

#include "d3d12_native_accessory.inc"

    struct CarrierSlots {
        std::array<uint8_t, kModelSlotCount> models{};
        std::array<uint8_t, 255> accessories{};

        static bool Elide(uint8_t flags) { return flags == MMS_DX12_CARRIER_CONSUME; }
    };

#include "d3d12_native_carrier_records.inc"

    struct MmeMaterialFlags {
        bool accessory, textured, additive, shader;
        unsigned sphereMode;
    };

    static uint32_t MmeDrawFlags(MMDApp& app, uint32_t mode, MmeMaterialFlags material) {
        uint32_t flags = 0;
        if (mode <= MMS_DX12_GEOMETRY_OBJECT_SS) {
            if (material.textured) flags |= MMS_DX12_GEOMETRY_USE_TEXTURE;
            if (material.sphereMode) flags |= MMS_DX12_GEOMETRY_USE_SPHERE_MAP;
            if (!material.accessory) flags |= MMS_DX12_GEOMETRY_USE_TOON;
            if (material.sphereMode == 2) flags |= MMS_DX12_GEOMETRY_SPHERE_MAP_ADD;
            if (material.sphereMode == 3) flags |= MMS_DX12_GEOMETRY_USE_SUBTEXTURE;
            if (material.additive) flags |= MMS_DX12_GEOMETRY_ADDITIVE;
            if (!material.accessory && material.shader && app.state.characterTransparentMode)
                flags |= MMS_DX12_GEOMETRY_CHARACTER_TRANSPARENT;
        }
        if (app.state.selfShadowEnabled && app.ShadowMode() == 2)
            flags |= MMS_DX12_GEOMETRY_SHADOW_PARTIAL;
        return flags;
    }

    void CaptureSceneCarriers(MMDApp& app, const CarrierSlots& carriers) {
        const bool shaderFrame = UseEffectModelRenderer(&app);
        const bool ground = GroundProjectionEnabled(app);
        const auto split = app.state.accessoryRenderSplitOrder;
        auto groundLight = frameLight;
        groundLight.Diffuse = {};
        // Buffer-only carriers may omit geometry entirely. Resolve the same
        // material maps the geometry renderer uses for its first draw.
        for (const auto& object : viewportObjects) {
            const auto slot = object.slot;
            if (object.kind == MMS_DX12_OBJECT_ACCESSORY) {
                if (!carriers.accessories[slot]) continue;
                auto& accessory = *app.AccessorySlot(slot);
                auto& cache = mmeObjectModulation[kModelSlotCount + slot];
                auto* mesh = native_mesh::AccessoryMesh(&accessory);
                if (!mesh || !accessory.materialCount || !accessory.materials || !accessory.visible ||
                    !d3dx::MeshMethod<DWORD(WINAPI*)(void*), 4>(mesh)(mesh)) continue;
                const auto* materials = static_cast<const D3DMATERIAL9*>(accessory.materials);
                unsigned first = 0;
                if (accessory.materialCount > 1) {
                    const auto& subsets = GetAccessoryMesh(slot, accessory, app.Renderer()->device).subsets;
                    first = accessory.materialCount;
                    for (unsigned i = 0; i < subsets.size(); ++i) {
                        if (subsets[i].empty()) continue;
                        first = std::min(first, i);
                    }
                    if (first == accessory.materialCount) continue;
                }
                cache.sceneModulation.useModelShaderModulation = 0;
                cache.lateAccessoryShader = false;
                const bool shader = shaderFrame && accessory.shadowEnabled;
                auto fixedMaterial = materials[first];
                fixedMaterial.Diffuse.a *= accessory.opacity;
                uint32_t mode = shader ? MMS_DX12_GEOMETRY_OBJECT_SS : MMS_DX12_GEOMETRY_OBJECT;
                if (ground && accessory.shadowEnabled && accessory.order >= split) {
                    mode = MMS_DX12_GEOMETRY_SHADOW;
                    fixedMaterial = ProjectedMaterial(app, true);
                    cache.sceneColors = ComposeMmeFixedColors(fixedMaterial, groundLight, true);
                } else {
                    cache.sceneColors = ComposeMmeBodyColors(app, fixedMaterial, true, shader, nullptr);
                    if (shader) {
                        cache.sceneModulation.retained = mmeShaderModulation;
                        cache.lateAccessoryShader = accessory.order >= split;
                    }
                }
                CaptureCarrierFixedState(cache, mode, fixedMaterial, true);
                const auto maps = mode <= MMS_DX12_GEOMETRY_OBJECT_SS ? AccessoryMaps(app, accessory, first) : MaterialMaps{};
                cache.sceneFlags = MmeDrawFlags(app, mode, {true, maps.diffuse || (maps.screen && accessoryScreen),
                    accessory.additiveBlend != 0, shader, maps.sphereMode});
                cache.sceneColorFrame = renderSerial;
                continue;
            }
            if (!carriers.models[slot]) continue;
            auto* raw = app.ModelSlot(slot);
            const auto& model = *mdl::Mdl(raw);
            auto& cache = mmeObjectModulation[slot];
            if (!model.loadComplete) continue;
            // MME takes the first intercepted draw, including shadow passes.
            unsigned first = model.materialCount;
            bool opaque = false, depth = false, projected = false;
            for (unsigned i = 0; i < model.materialCount; ++i) {
                const auto& material = mdl::Materials(raw)[i];
                if (!material.faceVertexCount) continue;
                depth |= material.diffuse[3] != .98f && (model.physicsMode != 2 ||
                    ((material.flags & 4) && !(material.flags & 0x40)));
                projected |= ground && CastsGroundShadow(app, model, material);
                if (opaque || (material.diffuse[3] <= 0 && !model.displayState)) continue;
                if (first == model.materialCount) first = i;
                if (material.diffuse[3] < 1 || model.displayState || model.postLoadFlag2) continue;
                bool baseAlpha = false, sphereAlpha = false;
                FindTexture(&app, material.texturePath, &baseAlpha);
                FindTexture(&app, material.spherePath, &sphereAlpha);
                if (!baseAlpha && !sphereAlpha) { first = i; opaque = true; }
            }
            const bool shader = shaderFrame && model.toonFlag;
            cache.sceneModulation.useModelShaderModulation = 0;
            MaterialMaps maps;
            auto fixedMaterial = mmeDeviceMaterial;
            uint32_t mode = shader ? MMS_DX12_GEOMETRY_OBJECT_SS : MMS_DX12_GEOMETRY_OBJECT;
            if (projected) {
                mode = MMS_DX12_GEOMETRY_SHADOW;
                fixedMaterial = ProjectedMaterial(app, false);
                cache.sceneColors = ComposeMmeFixedColors(fixedMaterial, groundLight, false);
            } else if (first != model.materialCount) {
                const auto& subset = mdl::Materials(raw)[first];
                maps = ModelMaps(app, subset, model.physicsMode == 2);
                std::memcpy(&fixedMaterial, &subset, sizeof(fixedMaterial));
                if (!shader && model.displayState) fixedMaterial.Diffuse.a = .5f;
                cache.sceneColors = ComposeMmeBodyColors(app, fixedMaterial, false, shader, subset.diffuseMirror);
                if (shader) cache.sceneModulation = {TextureModulation(raw, first), 1};
            } else {
                continue;
            }
            CaptureCarrierFixedState(cache, mode, fixedMaterial, false);
            cache.sceneFlags = MmeDrawFlags(app, mode,
                {false, maps.diffuse != nullptr, model.postLoadFlag2 != 0, shader, maps.sphereMode});
            cache.sceneColorFrame = renderSerial;
        }
    }

    static std::vector<ViewportModelIndices> ModelIndexSources(MMDApp& app, const CarrierSlots& carriers) {
        std::array<unsigned char*, kModelSlotCount + 1> ordered{};
        std::array<unsigned, kModelSlotCount + 1> slots{};
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            auto* model = app.ModelSlot(slot);
            if (!model || CarrierSlots::Elide(carriers.models[slot])) continue;
            const auto order = mdl::Mdl(model)->comboSelIndex;
            if (order <= kModelSlotCount && !ordered[order]) {
                ordered[order] = model;
                slots[order] = slot;
            }
        }
        std::vector<ViewportModelIndices> sources;
        for (unsigned order = 0; order < ordered.size(); ++order) {
            if (!ordered[order]) continue;
            const auto& model = *mdl::Mdl(ordered[order]);
            if (model.loadComplete && model.vertexCount && model.boneCount && model.materialCount)
                sources.push_back(ModelIndices(slots[order], model));
        }
        return sources;
    }

    struct GatherInputs {
        std::vector<unsigned char*> identity;
        std::vector<std::uint64_t> stamp;
        std::vector<unsigned> accessories;
        std::vector<std::uint64_t> accessorySamples;
        VertexPatchInputs patches;
        bool simulated = false;
    };

    GatherInputs DescribeGeometry(MMDApp* app, const CarrierSlots& carriers, double seconds) {
        GatherInputs inputs;
        auto& identity = inputs.identity;
        auto& stamp = inputs.stamp;
        auto& accessories = inputs.accessories;
        auto& simulated = inputs.simulated;
        for (unsigned slot = 0; slot < 255; ++slot) {
            auto* accessory = app->AccessorySlot(slot);
            if (!accessory || !accessory->visible || CarrierSlots::Elide(carriers.accessories[slot])) continue;
            if (!native_mesh::AccessoryMesh(accessory)) continue;
            accessories.push_back(slot);
        }
        std::stable_sort(accessories.begin(), accessories.end(), [&](auto a, auto b) {
            return app->AccessorySlot(a)->order < app->AccessorySlot(b)->order;
        });
        for(int i=0;i<kModelSlotCount;++i)if(auto* model=app->ModelSlot(i)){
            if (CarrierSlots::Elide(carriers.models[i])) continue;
            simulated |= pmx21::HasSoftBodies(model);
            identity.push_back(model);const auto& m=*mdl::Mdl(model);
            if (m.loadComplete && mesh_bake_cache::DescribeNativeMeshPlayback(model, seconds,
                inputs.patches.revision, inputs.patches.samples)) inputs.patches.models.set(i);
            stamp.insert(stamp.end(),{std::uint64_t(reinterpret_cast<uintptr_t>(model)),
                std::uint64_t(reinterpret_cast<uintptr_t>(m.pmxVertices)),
                std::uint64_t(reinterpret_cast<uintptr_t>(m.rawVertices)),
                m.vertexCount,m.boneCount,m.materialCount,std::uint64_t(m.comboSelIndex),m.loadComplete});
            for(std::uint32_t j=0;j<m.morphCount;++j){std::uint32_t bits;memcpy(&bits,&mdl::Morphs(model)[j].value,4);stamp.push_back(bits);}
        }
        for (const auto slot : accessories) {
            auto* accessory = app->AccessorySlot(slot);
            const auto& source = GetAccessoryMesh(slot, *accessory, app->Renderer()->device);
            const auto* replay = PrepareAccessoryReplay(*app, *accessory, slot, source, seconds);
            identity.push_back(reinterpret_cast<unsigned char*>(accessory));
            stamp.insert(stamp.end(), {uint64_t(slot), uint64_t(reinterpret_cast<uintptr_t>(source.source.Get())),
                uint64_t(source.vertices.size()), uint64_t(source.subsets.size())});
            inputs.accessorySamples.push_back(replay ? replay->revision : 0);
        }
        for (auto it = accessoryReplays.begin(); it != accessoryReplays.end();) {
            if (std::find(accessories.begin(), accessories.end(), it->first) == accessories.end()) {
                it = accessoryReplays.erase(it);
                aaSamples = 0;
            } else {
                ++it;
            }
        }
        for (auto it = accessoryMeshes.begin(); it != accessoryMeshes.end();) {
            if (!app->AccessorySlot(it->first)) it = accessoryMeshes.erase(it);
            else ++it;
        }
        return inputs;
    }

    static MmsDx12TextureModulationV1 TextureModulation(unsigned char* model, unsigned material) {
        if (mdl::Mdl(model)->physicsMode != 2 || !mdl::MaterialMorphAdd(model) || !mdl::MaterialMorphMul(model))
            return neutralModulation;
        const auto& add = mdl::MaterialMorphAdd(model)[material].channels;
        const auto& mul = mdl::MaterialMorphMul(model)[material].channels;
        MmsDx12TextureModulationV1 result;
        std::copy_n(add.textureTint, 4, result.values[MMS_DX12_TEXTURE_ADD]);
        std::copy_n(mul.textureTint, 4, result.values[MMS_DX12_TEXTURE_MULTIPLY]);
        std::copy_n(add.sphereTint, 4, result.values[MMS_DX12_SPHERE_TEXTURE_ADD]);
        std::copy_n(mul.sphereTint, 4, result.values[MMS_DX12_SPHERE_TEXTURE_MULTIPLY]);
        return result;
    }

    void Gather(MMDApp* app,const float world[16],Frame& f,unsigned frameSlot,
                const ViewportBonePreparation::Pose* preparedBones,
                const std::vector<ViewportModelIndices>& indexSources,
                const ViewportIndexPreparation::Topology* topology, const CarrierSlots& carriers,
                GatherInputs& inputs, bool geometry, bool preparedVertices, double seconds) {
        packed.bones.clear();packed.materials.clear();indices.clear();draws.clear();
        shadowModelRanges.clear();
        hasShadowGeometry = false;
        packed.parameters={0,false,false,true};
        simulatedGeometry = inputs.simulated;
        if (geometry) {
            geometryStamp = std::move(inputs.stamp);
            accessorySampleRevisions = std::move(inputs.accessorySamples);
            if (!vertexPatches.SameBinding(inputs.patches)) aaSamples = 0;
            vertexPatches = std::move(inputs.patches);
            ++geometryRevision;
            if (preparedVertices) vertexPreparation.Publish(*app, packed.vertices);
            else packed.vertices.clear();
        }
        packed.parameters.geometryRevision=geometryRevision;
        if(inputs.identity!=modelIdentity){WaitAll();aaSamples=0;textures.clear();++textureCacheRevision;viewportMaterialNames.clear();modelIdentity=std::move(inputs.identity);}
        unsigned vertexBase=0;
        const bool drawOutlines = (app->PlaybackActive() || app->UsesViewportTool()) &&
                                  !app->WireframeRenderingEnabled();
        const bool modelEffectFrame = UseEffectModelRenderer(app);
        if (topology) indices = topology->indices;
        for (const auto& source : indexSources) {
            const unsigned slot = source.slot;
            auto* model = app->ModelSlot(slot);
            auto& m = *mdl::Mdl(model);
            const auto* bones = preparedBones ? &preparedBones->models[slot] : nullptr;
            const bool packVertices = geometry && !preparedVertices;
            if (!PrepareGpuModelInput(app, model, world, one, packVertices, bones))
                throw std::runtime_error("Native model has an unsupported skinning type");
            const unsigned base=vertexBase,boneBase=unsigned(packed.bones.size()),materialBase=unsigned(packed.materials.size());
            vertexBase+=m.vertexCount;
            if (m.vertexCount && m.indexCount && !app->ModelNonDisplayMode()) {
                shadowModelRanges.push_back({base, m.vertexCount});
            }
            hasShadowGeometry |= m.vertexCount && !(carriers.models[slot] & MMS_DX12_CARRIER_CONSUME);
            if (packVertices) {
                const size_t offset = packed.vertices.size();
                const size_t n = one.vertices.size();
                const unsigned boneCount = unsigned(one.bones.size());
                packed.vertices.resize(offset + n);
                auto* dst = packed.vertices.data() + offset;
                const auto* src = one.vertices.data();
                if (n >= 16384) {
#pragma omp parallel for schedule(static)
                    for (int i = 0; i < int(n); ++i) {
                        dst[i] = src[i];
                        RebaseGpuVertex(dst[i], boneCount, boneBase, materialBase);
                    }
                } else {
                    for (size_t i = 0; i < n; ++i) {
                        dst[i] = src[i];
                        RebaseGpuVertex(dst[i], boneCount, boneBase, materialBase);
                    }
                }
            }
            if (geometry && m.vertexCount && vertexPatches.models.test(slot)) {
                if (base > packed.vertices.size() || m.vertexCount > packed.vertices.size() - base)
                    throw std::runtime_error("Missing native model vertex stream");
                ApplyNativeVertexPatch(model, seconds, packed.vertices.data() + base, m.vertexCount);
            }
            packed.bones.insert(packed.bones.end(),one.bones.begin(),one.bones.end());packed.materials.insert(packed.materials.end(),one.materials.begin(),one.materials.end());
            const unsigned first = topology ? topology->first[slot] : unsigned(indices.size());
            const bool pmx = source.pmx;
            if (!topology) AppendViewportModelIndices(indices, source, base);
            mesh_bake_cache::EntryInfo modelBakeInfo;
            const bool capturedModelEffect = mesh_bake_cache::ActiveAt(model, seconds) &&
                mesh_bake_cache::InfoAt(model, seconds, modelBakeInfo) && modelBakeInfo.includesLegacyGeometry;
            unsigned consumed=0;
            for(unsigned i=0;i<m.materialCount;++i){const auto& mat=mdl::Materials(model)[i];const unsigned count=unsigned(mat.faceVertexCount);
                if(count>m.indexCount-consumed||count%3)throw std::runtime_error("Native invalid material index span");
                if(draws.size()>=10000)throw std::runtime_error("Native material capacity exceeded");
                Draw draw{};draw.first=first+consumed;draw.count=count;draw.textureSlot=frameSlot*30000+unsigned(draws.size())*3;
                draw.modelSlot=unsigned(slot);draw.materialIndex=i;
                draw.vertexBase = base;
                draw.capturedEffectGeometry = capturedModelEffect;
                draw.modulation = TextureModulation(model, i);
                draw.counts = {static_cast<int32_t>(m.vertexCount), static_cast<int32_t>(m.materialCount)};
                draw.carrierOnly = (carriers.models[slot] & MMS_DX12_CARRIER_CONSUME) != 0;
                const auto maps = ModelMaps(*app, mat, pmx);
                draw.diffuseAlpha = maps.diffuseAlpha;
                draw.sphereMode = maps.sphereMode;
                draw.alpha = mat.diffuse[3] < 1 || m.displayState || m.postLoadFlag2 ||
                    maps.diffuseAlpha || (maps.sphereMode && maps.sphereAlpha);
#if !MMD_ORIGINAL_PROFILE
                auto* toon=ResolveModelToonTexture(app,app->Renderer(),m,mat);
#else
                IDirect3DTexture9* toon=app->ToonTexture(0);
                if(mat.toonPath[0])toon=FindTexture(app,mat.toonPath);
                else if(mat.toonReference<10)toon=app->ToonTexture(mat.toonReference+1);
#endif
                draw.diffuseTexture=Descriptor(maps.diffuse,f,draw.textureSlot);
                draw.sphereTexture = Descriptor(maps.sphere,f,draw.textureSlot+1);
                draw.toonTexture = Descriptor(toon,f,draw.textureSlot+2);
                std::copy_n(mat.diffuseMirror, 3, draw.materialAmbient);
                draw.materialAmbient[3] = m.displayState ? .5f : mat.diffuse[3];
                std::copy_n(mat.ambient, 3, draw.emissive);
                std::copy_n(mat.ambient, 3, draw.fxAmbient);
                draw.fxAmbient[3] = draw.fxEmissive[3] = 1.f;
                std::copy_n(mat.specular, 3, draw.specular);
                draw.specular[3]=mat.specularPower;
                std::memcpy(&draw.fxMaterial, &mat, sizeof(draw.fxMaterial));
                const bool useEffect = modelEffectFrame && m.toonFlag;
                draw.fixedModelLight = !useEffect;
                draw.mmeShaderMaterial = useEffect;
                draw.mmeShaderOutline = modelEffectFrame;
                draw.halfTransparentModel = useEffect && app->state.characterTransparentMode;
                draw.alpha |= draw.halfTransparentModel;
                if (!useEffect && m.displayState) draw.fxMaterial.Diffuse.a = .5f;
                ResolveModelEffectToonColor(app, app->Renderer(), model, mat, i, draw.toonColor);
                if (useEffect) {
                    std::copy_n(draw.toonColor, 4, draw.fxToonColor);
                } else {
                    const auto fixedToon = mms::dx9::ReadFixedToonColor(toon);
                    std::copy(fixedToon.begin(), fixedToon.end(), draw.fxToonColor);
                }
                draw.castsShadow=mat.diffuse[3]!=0.9800000190734863f && (!pmx || ((mat.flags&4) && !(mat.flags&0x40)));
                draw.modelEffect = m.toonFlag != 0;
                draw.zplotCaster = draw.castsShadow && draw.modelEffect;
                draw.receivesShadow=!pmx || (mat.flags&8);
                draw.castsGroundShadow = CastsGroundShadow(*app, m, mat);
                draw.shadowTwoSided=pmx?(mat.flags&1)!=0:mat.doubleSided!=0;
                draw.edge=drawOutlines && m.edgeScale>0 && m.postLoadFlag2==0 &&
                    mat.doubleSided!=0 && m.displayState==0 && (!pmx || !(mat.flags & 0xC0));
                if (draw.edge && draw.count) ReadEdgeColor(*app, draw, mat, pmx, modelEffectFrame);
                draw.twoSided=(!pmx&&draw.materialAmbient[3]<1)||(pmx&&(mat.flags&1));draw.additive=m.postLoadFlag2!=0;
                draws.push_back(draw);consumed+=count;}
        }
        accessoryMaterialNames.clear();
        for (const auto slot : inputs.accessories) {
            auto* accessory = app->AccessorySlot(slot);
            if (auto names = mesh_bake_cache::ImportedMaterialNames(accessory))
                accessoryMaterialNames.emplace(slot, std::move(names));
            mesh_bake_cache::EntryInfo accessoryBakeInfo;
            const bool capturedAccessoryEffect = mesh_bake_cache::ActiveAt(accessory, seconds) &&
                mesh_bake_cache::InfoAt(accessory, seconds, accessoryBakeInfo) && accessoryBakeInfo.includesLegacyGeometry;
            GatherAccessory(*app, *accessory, slot, vertexBase, geometry, f, frameSlot,
                (carriers.accessories[slot] & MMS_DX12_CARRIER_CONSUME) != 0, modelEffectFrame, capturedAccessoryEffect);
        }
        const int split = app->state.accessoryRenderSplitOrder;
        std::stable_partition(draws.begin(), draws.end(), [split](const Draw& draw) {
            return draw.accessory && int(draw.accessoryOrder) < split;
        });
    }
    static std::vector<uint32_t> CaptureAccessoryState(MMDApp& app) {
        std::vector<uint32_t> state;
        const auto pushFloat = [&](float v) {
            uint32_t bits = 0;
            std::memcpy(&bits, &v, sizeof(bits));
            state.push_back(bits);
        };
        for (uint32_t slot = 0; slot < 255; ++slot) {
            const auto* accessory = app.AccessorySlot(slot);
            if (!accessory) continue;
            state.push_back(slot);
            state.push_back(static_cast<uint32_t>(accessory->order));
            state.push_back(static_cast<uint32_t>(accessory->parentModel));
            state.push_back(static_cast<uint32_t>(accessory->parentBone));
            state.push_back((accessory->visible ? 1u : 0u) |
                            (accessory->shadowEnabled ? 2u : 0u) |
                            (accessory->additiveBlend ? 4u : 0u));
            for (float v : accessory->position) pushFloat(v);
            for (float v : accessory->rotation) pushFloat(v);
            pushFloat(accessory->scale);
            pushFloat(accessory->opacity);
        }
        return state;
    }

    uint64_t ViewportSceneRevision(const MmsDx12ViewportFrameV1& frame, int timelineFrame,
                                  bool sorting, bool playback, const std::vector<uint32_t>& accessoryState) {
        auto& state = viewportScene;
        if (playback || simulatedGeometry || !frame.vertices) {
            state.valid = false;
            state.consecutivePoseChanges = 0;
            return 0;
        }
        std::array<float, 22> cameraAndLight{};
        std::copy_n(frame.unjitteredWorldViewProjection, 16, cameraAndLight.begin());
        std::copy_n(frame.lightDirection, 3, cameraAndLight.begin() + 16);
        std::copy_n(frame.lightColor, 3, cameraAndLight.begin() + 19);
        const auto sameRecords = [](const auto& left, const auto& right) {
            return left.size() == right.size() && (left.empty() ||
                std::memcmp(left.data(), right.data(), left.size() * sizeof(left.front())) == 0);
        };
        const bool poseChanged = !sameRecords(state.bones, packed.bones);
        state.consecutivePoseChanges = state.valid && poseChanged
            ? std::min(2u, state.consecutivePoseChanges + 1) : 0;
        if (!state.valid || state.geometry != geometryRevision || state.timelineFrame != timelineFrame ||
            state.width != frame.width || state.height != frame.height || state.sorting != sorting ||
            state.cameraAndLight != cameraAndLight || state.indices != indices ||
            poseChanged || !sameRecords(state.materials, viewportMaterials) ||
            !sameRecords(state.styles, viewportMaterialStyles) || state.accessoryState != accessoryState) {
            state.geometry = geometryRevision;
            state.timelineFrame = timelineFrame;
            state.width = frame.width;
            state.height = frame.height;
            state.sorting = sorting;
            state.cameraAndLight = cameraAndLight;
            state.bones = packed.bones;
            state.indices = indices;
            state.materials = viewportMaterials;
            state.styles = viewportMaterialStyles;
            state.accessoryState = accessoryState;
            ++state.revision;
            state.valid = true;
        }
        return state.revision;
    }
    void OpenList(Frame& frame, ComPtr<ID3D12GraphicsCommandList>& list) {
        if (!list) {
            Check12(Device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                frame.allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "native viewport pass list");
        } else {
            Check12(list->Reset(frame.allocator.Get(), nullptr), "native viewport pass reset");
        }
        plugins::Dx12ReadbackHost::Get().RegisterList(Device(), generation, frame.renderSerial, list.Get(), frame.allocator.Get());
    }
    struct PostprocessRecording {
        Native& renderer;
        Frame& frame;
        D3D12_CPU_DESCRIPTOR_HANDLE colorRtv;
        unsigned slot = 0;
        size_t nextList = 0, retainedStart = 0;

        static ID3D12GraphicsCommandList* Begin(void* context) noexcept {
            auto& self = *static_cast<PostprocessRecording*>(context);
            // Reset/Close may still succeed for command lists after removal.
            // Do not hand a removed device or its targets to another plugin.
            if (FAILED(self.renderer.Device()->GetDeviceRemovedReason())) return nullptr;
            auto& frame = self.frame;
            try {
                // Finish can append without allocating after recording starts.
                if (frame.submission.size() == frame.submission.capacity())
                    frame.submission.reserve(frame.submission.size() + 4);
                if (self.nextList == frame.postprocessLists.size()) frame.postprocessLists.emplace_back();
                auto& list = frame.postprocessLists[self.nextList];
                self.renderer.OpenList(frame, list);
                if (self.slot < self.renderer.frameDataContexts.size())
                    self.renderer.frameDataContexts[self.slot].commands = list.Get();
                list->OMSetRenderTargets(1, &self.colorRtv, FALSE, nullptr);
                SetScriptViewport(list.Get(), self.renderer.width, self.renderer.height);
                self.retainedStart = frame.retained.size();
                return list.Get();
            } catch (...) {
                if (self.slot < self.renderer.frameDataContexts.size())
                    self.renderer.frameDataContexts[self.slot].commands = nullptr;
                if (self.nextList < frame.postprocessLists.size()) frame.postprocessLists[self.nextList].Reset();
                return nullptr;
            }
        }
        static bool Finish(void* context, bool recorded) noexcept {
            auto& self = *static_cast<PostprocessRecording*>(context);
            if (self.slot < self.renderer.frameDataContexts.size())
                self.renderer.frameDataContexts[self.slot].commands = nullptr;
            auto& list = self.frame.postprocessLists[self.nextList++];
            const auto removed = self.renderer.Device()->GetDeviceRemovedReason();
            const auto closed = FAILED(removed) ? removed : list->Close();
            const bool accepted = recorded && SUCCEEDED(closed);
            if (accepted) self.frame.submission.push_back(list.Get());
            else self.frame.retained.resize(self.retainedStart);
            if (FAILED(closed)) list.Reset();
            return accepted;
        }
    };
    void InitializeSort() {
        if (sortPso) return;
        D3D12_ROOT_PARAMETER parameters[5]{};
        for (UINT i=0; i<2; ++i) {
            parameters[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
            parameters[i].Descriptor.ShaderRegister=i;
            parameters[i+2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
            parameters[i+2].Descriptor.ShaderRegister=i;
        }
        parameters[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[4].Constants.Num32BitValues=12;
        Root(parameters,5,sortRoot);
        const auto code=Compile(kSortShader,"main","cs_5_1");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=sortRoot.Get();
        desc.CS={code->GetBufferPointer(),code->GetBufferSize()};
        Check12(Device()->CreateComputePipelineState(&desc,IID_PPV_ARGS(&sortPso)),"native transparent sort PSO");
    }
    D3D12_RESOURCE_STATES SortTransparent(Frame& frame,gpu::Ticket ticket,const D3DMATRIX& view) {
        constexpr UINT threads=64;
        constexpr UINT maxTriangles=1u<<21;
        unsigned maxPadded=1;
        for (const auto& draw:draws) if (draw.alpha && draw.count>3) {
            const auto triangles=draw.count/3;
            if (triangles>maxTriangles) throw std::runtime_error("Native transparent material too large");
            unsigned padded=1;
            while (padded<triangles) padded*=2;
            maxPadded=std::max(maxPadded,padded);
        }
        if (maxPadded==1) return D3D12_RESOURCE_STATE_COPY_DEST;
        InitializeSort();
        Buffer(frame.sortKeys,UINT64(maxPadded)*8,D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto* commands=frame.list.Get();
        auto barrier=Barrier(frame.indices.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        commands->ResourceBarrier(1,&barrier);
        commands->SetPipelineState(sortPso.Get());
        commands->SetComputeRootSignature(sortRoot.Get());
        commands->SetComputeRootShaderResourceView(0,skin.OutputResource(ticket)->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(1,frame.sourceIndices->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(2,frame.sortKeys->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(3,frame.indices->GetGPUVirtualAddress());
        D3D12_RESOURCE_BARRIER uav{};
        uav.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        for (const auto& draw:draws) if (draw.alpha && draw.count>3) {
            struct Constants { unsigned first,count,padded,mode,k,j,reserved[2]; float depth[4]; };
            Constants values{draw.first,draw.count/3,1,0,0,0,{}, {view._13,view._23,view._33,view._43}};
            while (values.padded<values.count) values.padded*=2;
            const auto dispatch=[&] {
                commands->SetComputeRoot32BitConstants(4,12,&values,0);
                commands->Dispatch((values.padded+threads-1)/threads,1,1);
                commands->ResourceBarrier(1,&uav);
            };
            dispatch();
            values.mode=1;
            for (values.k=2;values.k<=values.padded;values.k*=2)
                for (values.j=values.k/2;values.j;values.j/=2) dispatch();
            values.mode=2;
            dispatch();
        }
        return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    }
    MmsDx12ViewportMaterialIdentityV1 MaterialIdentity(MMDApp& app, const Draw& draw) {
        if (draw.accessory) {
            const auto group = accessoryMaterialNames.find(draw.modelSlot);
            const wchar_t* name = group != accessoryMaterialNames.end() && draw.materialIndex < group->second->size()
                ? (*group->second)[draw.materialIndex].c_str() : L"";
            return {app.AccessorySlot(draw.modelSlot)->sourcePath, name, draw.modelSlot, draw.materialIndex};
        }
        const auto& model = *mdl::Mdl(app.ModelSlot(draw.modelSlot));
        const auto key = std::make_pair(draw.modelSlot, draw.materialIndex);
        auto name = viewportMaterialNames.find(key);
        if (name == viewportMaterialNames.end())
            name = viewportMaterialNames.emplace(key, text_encoding::MaterialName(model, draw.materialIndex, false)).first;
        return {model.path, name->second.c_str(), draw.modelSlot, draw.materialIndex};
    }
    static MmsDx12ViewportMaterialV1 MaterialData(const Draw& draw, const GroundShadow* shadow = nullptr) noexcept {
        MmsDx12ViewportMaterialV1 material{};
        material.firstIndex = draw.first;
        material.indexCount = draw.count;
        material.flags = (draw.diffuseAlpha ? MMS_DX12_VIEWPORT_MATERIAL_ALPHA : 0u) |
            (draw.accessory ? MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY : 0u);
        if (shadow) {
            std::copy_n(&shadow->Material(draw).Diffuse.r, 4, material.diffuse);
            material.flags &= ~MMS_DX12_VIEWPORT_MATERIAL_ALPHA;
        } else {
            std::copy_n(draw.materialAmbient, 4, material.diffuse);
            material.diffuseTexture = draw.diffuseTexture;
        }
        return material;
    }
#include "d3d12_native_mesh_capture.inc"
#include "d3d12_native_geometry_script.inc"

    struct GeometryBatch {
        ID3D12Device* device;
        bool anisoPointMipSupported;
        bool ready = false, scripted = false;
        MmsDx12GeometryScriptV1 script{};
        std::vector<ComPtr<ID3D12PipelineState>> pipelines;
        std::vector<MmsDx12GeometryCommandV1> commands;
        std::vector<ScriptBindings> bindings;
        Native* uploadOwner = nullptr;
        Frame* uploadFrame = nullptr;

        static MmsResult MMS_CALL ReadAssetCommands(void* context, MmsDx12GeometryAssetCommandsV1* out) noexcept {
            if (!context || !out) return MMS_E_ARGUMENT;
            auto& batch = *static_cast<GeometryBatch*>(context);
            if (!batch.uploadOwner || !batch.uploadFrame) return MMS_E_UNSUPPORTED;
            return batch.uploadOwner->BorrowAssetCommands(*batch.uploadFrame, out);
        }

        static MmsResult MMS_CALL UploadTexture(void* context, ID3D12Resource* destination, ID3D12Resource* upload) noexcept {
            if (!context) return MMS_E_ARGUMENT;
            auto& batch = *static_cast<GeometryBatch*>(context);
            if (!batch.uploadOwner || !batch.uploadFrame) return MMS_E_UNSUPPORTED;
            try { return batch.uploadOwner->RecordScriptTextureUpload(*batch.uploadFrame, destination, upload); }
            catch (...) { return MMS_E_FAILED; }
        }

        static MmsResult MMS_CALL SubmitUniforms(void* context, const MmsDx12GeometryCommandV1* commands,
            const MmsDx12GeometryUniformDataV1* uniforms, uint32_t count) noexcept {
            return SubmitGpuUniforms(context, commands, uniforms, nullptr, count);
        }

        static MmsResult MMS_CALL SubmitGpuUniforms(void* context, const MmsDx12GeometryCommandV1* commands,
            const MmsDx12GeometryUniformDataV1* uniforms, const MmsDx12GeometryUniformPatchesV1* patches,
            uint32_t count) noexcept {
            if (count > 256) return MMS_E_ARGUMENT;
            return SubmitExtended(context, commands, uniforms, patches, count);
        }

        static MmsResult MMS_CALL SubmitExtended(void* context, const MmsDx12GeometryCommandV1* commands,
            const MmsDx12GeometryUniformDataV1* uniforms, const MmsDx12GeometryUniformPatchesV1* patches,
            uint32_t count) noexcept {
            if (!context || (count && !commands) || (patches && !uniforms)) return MMS_E_ARGUMENT;
            auto& batch = *static_cast<GeometryBatch*>(context);
            if (batch.ready) return MMS_E_BUSY;
            try {
                auto bindings = std::move(batch.bindings);
                bindings.clear();
                if (count <= 256) bindings.reserve(count);
                for (uint32_t i = 0; i < count; ++i) {
                    auto& binding = bindings.emplace_back();
                    std::copy(std::begin(commands[i].inputs), std::end(commands[i].inputs), binding.inputs.begin());
                    if (uniforms && uniforms[i].extraInputCount) {
                        const auto& supplemental = uniforms[i];
                        if (!supplemental.extraInputs || !commands[i].pipeline ||
                            supplemental.extraInputCount > MMS_DX12_GEOMETRY_EXTRA_INPUTS) return MMS_E_ARGUMENT;
                        std::copy_n(supplemental.extraInputs, supplemental.extraInputCount,
                            binding.inputs.begin() + MMS_DX12_GEOMETRY_SCRIPT_INPUTS);
                    }
                    if (!ValidateScriptCommand(batch.device, batch.script, commands[i], binding.inputs))
                        return MMS_E_ARGUMENT;
                    // The submitting plugin may release its PSO when this callback returns.
                    binding.pipeline = commands[i].pipeline;
                    if ((commands[i].op & MMS_DX12_GEOMETRY_SCRIPT_OP_MASK) == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE)
                        binding.depthValue = binding.inputs[0].resource;
                    if (!uniforms) continue;
                    if (uniforms[i].register0Stages & ~3u) return MMS_E_ARGUMENT;
                    binding.register0Stages = uniforms[i].register0Stages;
                    const void* data[]{uniforms[i].vertex, uniforms[i].pixel};
                    const uint32_t sizes[]{uniforms[i].vertexBytes, uniforms[i].pixelBytes};
                    for (unsigned stage = 0; stage < 2; ++stage) {
                        if (sizes[stage] && (!data[stage] || !commands[i].pipeline ||
                            sizes[stage] > MMS_DX12_GEOMETRY_UNIFORM_BYTES || sizes[stage] % 16)) return MMS_E_ARGUMENT;
                        if (patches && patches[i].counts[stage]) {
                            const auto patchCount = patches[i].counts[stage];
                            const auto* stagePatches = patches[i].stages[stage];
                            if (!stagePatches || patchCount > sizes[stage] / 16) return MMS_E_ARGUMENT;
                            auto& copies = binding.uniformPatches[stage];
                            copies.reserve(patchCount);
                            for (uint32_t j = 0; j < patchCount; ++j) {
                                const auto& patch = stagePatches[j];
                                if (!patch.bytes || (patch.bytes | patch.destinationOffset | patch.sourceOffset) % 16 ||
                                    patch.destinationOffset > sizes[stage] || patch.bytes > sizes[stage] - patch.destinationOffset ||
                                    !OwnsScriptResource(batch.device, patch.source)) return MMS_E_ARGUMENT;
                                const auto desc = patch.source->GetDesc();
                                if (desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || patch.sourceOffset > desc.Width ||
                                    patch.bytes > desc.Width - patch.sourceOffset) return MMS_E_ARGUMENT;
                                copies.push_back({ComPtr<ID3D12Resource>(patch.source), patch.sourceOffset,
                                    patch.destinationOffset, patch.bytes});
                            }
                            std::sort(copies.begin(), copies.end(), [](const auto& a, const auto& b) {
                                return a.destinationOffset < b.destinationOffset;
                            });
                            for (size_t j = 1; j < copies.size(); ++j)
                                if (copies[j-1].destinationOffset + copies[j-1].bytes > copies[j].destinationOffset)
                                    return MMS_E_ARGUMENT;
                        }
                        const auto mask = uniforms[i].samplerMasks[stage];
                        if (mask) {
                            if (!commands[i].pipeline || !uniforms[i].samplers[stage] ||
                                mask >= (1u << MMS_DX12_GEOMETRY_SAMPLERS)) return MMS_E_ARGUMENT;
                            binding.samplerMasks[stage] = mask;
                            for (unsigned s = 0; s < MMS_DX12_GEOMETRY_SAMPLERS; ++s) {
                                if ((mask & (1u << s)) == 0) continue;
                                const auto& state = uniforms[i].samplers[stage][s];
                                if (!ValidScriptSampler(state, batch.anisoPointMipSupported)) return MMS_E_ARGUMENT;
                                binding.samplers[stage][s] = state;
                            }
                        }
                        if (!sizes[stage]) continue;
                        const auto* bytes = static_cast<const uint8_t*>(data[stage]);
                        binding.uniforms[stage].assign(bytes, bytes + sizes[stage]);
                    }
                }
                if (batch.uploadOwner && batch.uploadFrame &&
                    !batch.uploadOwner->ScriptDescriptorsFit(*batch.uploadFrame, commands, bindings)) return MMS_E_MEMORY;
                if (count) batch.commands.assign(commands, commands + count);
                else batch.commands.clear();
                batch.bindings = std::move(bindings);
                batch.scripted = batch.ready = true;
                return MMS_OK;
            } catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
            catch (const std::length_error&) { return MMS_E_MEMORY; }
            catch (...) { return MMS_E_FAILED; }
        }

        static MmsResult MMS_CALL SubmitScript(void* context, const MmsDx12GeometryCommandV1* commands,
                                              uint32_t count) noexcept {
            return SubmitUniforms(context, commands, nullptr, count);
        }

        static MmsResult MMS_CALL Submit(void* context, ID3D12PipelineState* const* states,
                                        uint32_t count) noexcept {
            if (!context || (count && !states) || count > 64) return MMS_E_ARGUMENT;
            auto& batch = *static_cast<GeometryBatch*>(context);
            if (batch.ready) return MMS_E_BUSY;
            try {
                batch.pipelines.clear();
                batch.pipelines.reserve(count);
                for (uint32_t i = 0; i < count; ++i) {
                    ComPtr<ID3D12Device> device;
                    if (!states[i] || FAILED(states[i]->GetDevice(IID_PPV_ARGS(&device))) || device.Get() != batch.device)
                        return MMS_E_ARGUMENT;
                    batch.pipelines.emplace_back(states[i]);
                }
                batch.scripted = false;
                batch.ready = true;
                return MMS_OK;
            } catch (...) { return MMS_E_FAILED; }
        }

        MmsDx12GeometryProgramV1 Program(MMDApp& app, const Draw& draw, uint32_t mode) {
            return {mode, MmeDrawFlags(app, mode, {draw.accessory, draw.diffuseTexture != nullptr,
                draw.additive, draw.mmeShaderMaterial, draw.sphereMode}), this, Submit};
        }
    };

    MmsDx12GeometryUniformsV1 UniformContext(const MMDApp& app) const {
        MmsDx12GeometryUniformsV1 uniforms{};
        std::copy_n(effectClocks.values, 4, uniforms.clocks);
        std::memcpy(uniforms.lightViewProjection, shadowProjection.data(), sizeof(uniforms.lightViewProjection));
        uniforms.submit = GeometryBatch::SubmitUniforms;
        uniforms.uploadTexture = GeometryBatch::UploadTexture;
        return uniforms;
    }

    static MmsDx12GeometryGpuUniformsV1 GpuUniformContext(const GeometryBatch& batch, const Draw& draw, bool shadow) {
        MmsDx12GeometryGpuUniformsV1 gpu{GeometryBatch::ReadAssetCommands, GeometryBatch::SubmitGpuUniforms};
        const auto input = [](ID3D12Resource* texture) -> MmsDx12GeometryInputV1 {
            return texture ? MmsDx12GeometryInputV1{texture, texture->GetDesc().Format} : MmsDx12GeometryInputV1{};
        };
        if (!shadow) {
            gpu.materialTextures[0] = input(draw.diffuseTexture);
            gpu.materialTextures[1] = input(draw.sphereTexture);
            gpu.materialTextures[2] = input(draw.toonTexture);
        }
        gpu.frameSerial = batch.uploadFrame ? batch.uploadFrame->renderSerial : 0;
        return gpu;
    }

    static MmsDx12GeometryDrawStateV1 IdentityDrawState() noexcept {
        MmsDx12GeometryDrawStateV1 state{};
        for (unsigned i = 0; i < 4; ++i) state.worldSuffix[i * 5] = 1;
        return state;
    }

    ComPtr<ID3D12PipelineState> SelectMaterial(MMDApp& app, GeometryBatch& batch, const Draw& draw,
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint32_t mode, uint32_t flags,
        const GroundShadow* shadow = nullptr) {
        MmsDx12MaterialDrawV1 payload{};
        payload.h = {sizeof(payload), 1, 0};
        payload.deviceGeneration = generation;
        payload.device = Device();
        payload.projectPath = app.EnvFileName();
        payload.identity = MaterialIdentity(app, draw);
        payload.material = MaterialData(draw, shadow);
        payload.pipeline = &desc;
        payload.flags = flags;
        payload.program = batch.Program(app, draw, mode);
        payload.script = batch.script;
        payload.uniforms = UniformContext(app);
        payload.state = shadow ? shadow->DrawState(desc.DSVFormat) : IdentityDrawState();
        payload.gpu = GpuUniformContext(batch, draw, shadow != nullptr);
        payload.modulation = draw.modulation;
        std::copy_n(draw.fxEdgeColor, 4, payload.edgeColor);
        if (shadow) ReadGroundShadowColor(draw, *shadow, payload.groundShadowColor);
        payload.mmeColors = ReadMmeMaterialColors(app, draw, mode, shadow);
        payload.counts = draw.counts;
        payload.mmeModulation = CaptureMmeModulation(draw, mode);
        payload.submitExtended = GeometryBatch::SubmitExtended;
        payload.dataContext = nullptr;
        payload.queryData = [](void*, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
            if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
            if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
            if (outStruct) {
                if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
                MmsHeader header{};
                std::memcpy(&header, outStruct, sizeof(header));
                if (header.size != outSize) return MMS_E_ARGUMENT;
                if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
            }
            return MMS_E_UNSUPPORTED;
        };
        ComPtr<ID3D12PipelineState> pipeline;
        const auto samplerState = DrawSamplerState(app, draw, mode);
        SamplerSelection samplerScope(payload.script.scene, samplerState);
        pipeline.Attach(plugins::SelectDx12Material(payload, &batch.ready, mode));
        return pipeline;
    }

    void BindDrawTextures(ID3D12GraphicsCommandList* commands, const Draw& draw, unsigned slot, bool projected) {
        auto srv = srvs->GetGPUDescriptorHandleForHeapStart();
        const auto index = projected ? ProjectedTextureStart + slot * 3 : draw.textureSlot;
        srv.ptr += size_t(index) * srvStep;
        commands->SetGraphicsRootDescriptorTable(2, srv);
    }

    void DrawMaterialGeometry(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands, const Draw& draw,
        GeometryBatch& batch, D3D12_GPU_VIRTUAL_ADDRESS hostConstants,
        ComPtr<ID3D12PipelineState> replacement, ID3D12PipelineState* fallback,
        size_t captureDrawIndex = SIZE_MAX) {
        if (!batch.scripted) {
            commands->SetGraphicsRootConstantBufferView(1, hostConstants);
            commands->SetGraphicsRootConstantBufferView(11, hostConstants);
            BindScriptSamplers(frame, commands, 0);
            BindScriptSamplers(frame, commands, 1);
        }
        const auto record = [&](ID3D12PipelineState* pso, bool captureSo) {
            commands->SetPipelineState(pso);
            if (captureSo && captureDrawIndex != SIZE_MAX) {
                const auto slice = AllocateMeshCaptureSlice(commands, captureDrawIndex, 1u);
                BindMeshCaptureSlice(commands, slice);
                commands->DrawIndexedInstanced(draw.count, 1, draw.first, 0, 0);
                UnbindMeshCaptureSlice(commands);
            } else {
                commands->DrawIndexedInstanced(draw.count, 1, draw.first, 0, 0);
            }
        };
        if (batch.ready && batch.scripted) {
            try {
                RecordGeometryScript(frame, slot, commands, draw, hostConstants, batch.script, batch.commands, batch.bindings,
                    captureDrawIndex);
            } catch (...) {
                // An offscreen callback can only return an MMS error. Do not submit its partially recorded list.
                frame.scriptRecordingError = std::current_exception();
                throw;
            }
        } else if (batch.ready) {
            for (auto& pipeline : batch.pipelines) {
                frame.materialPipelines.push_back(std::move(pipeline));
                record(frame.materialPipelines.back().Get(), true);
            }
        } else if (replacement) {
            frame.materialPipelines.push_back(std::move(replacement));
            record(frame.materialPipelines.back().Get(), true);
        } else if (fallback) {
            record(fallback, false);
        }
        batch.ready = batch.scripted = false;
        batch.commands.clear();
        batch.bindings.clear();
        batch.pipelines.clear();
    }

    struct OffscreenReplay {
        Native& native;
        MMDApp& app;
        Frame& frame;
        ID3D12Resource* vertices;
        unsigned slot;
        const MmsDx12ViewportFrameV1* scene = nullptr;
        const D3DMATRIX* worldViewProjection = nullptr;
        const D3DMATRIX* worldView = nullptr;
        bool selfShadow = false;
        const GroundShadow* projected = nullptr;
        bool beforeSceneGeometry = false;
        OffscreenReplay* afterNestedGeometry = nullptr;
        const MmsDx12SamplerStateSnapshotV1* materialSamplers = nullptr;
        DWORD samplerThread = GetCurrentThreadId();

        const CarrierDrawRecord* CarrierRecord(bool accessory, unsigned objectSlot) const {
            const auto& records = native.carrierRecords;
            const auto& record = records.objects[(accessory ? kModelSlotCount : 0) + objectSlot];
            if (record.draw == SIZE_MAX || (beforeSceneGeometry && record.order >= records.firstStandardDraw)) return nullptr;
            return &record;
        }
    };

    struct SamplerSelection {
        OffscreenReplay* replay = nullptr;
        const MmsDx12SamplerStateSnapshotV1* previous = nullptr;
        SamplerSelection(const MmsDx12ViewportFrameV1* scene, const MmsDx12SamplerStateSnapshotV1& state) {
            if (scene && scene->readObject == ReadViewportObject && scene->offscreen) {
                replay = static_cast<OffscreenReplay*>(scene->offscreen);
                previous = std::exchange(replay->materialSamplers, &state);
            }
        }
        ~SamplerSelection() { if (replay) replay->materialSamplers = previous; }
    };

    void DescribeViewportMaterials(MMDApp& app) {
        viewportMaterials.clear();
        viewportMaterialStyles.clear();
        viewportMaterialShadows.clear();
        viewportMaterialIdentities.clear();
        viewportMaterials.reserve(draws.size());
        viewportMaterialStyles.reserve(draws.size());
        viewportMaterialShadows.reserve(draws.size());
        viewportMaterialIdentities.reserve(draws.size());
        for (const auto& draw : draws) {
            if (!draw.count || draw.carrierOnly) continue;
            viewportMaterials.push_back(MaterialData(draw));
            viewportMaterialStyles.push_back({draw.toonTexture, draw.sphereTexture, draw.sphereMode,
                offsetof(gpu::Output, additionalUv)});
            // The same MMD material flags the native shadow map obeys, so a
            // plugin can stop shadowing materials the model author excluded.
            viewportMaterialShadows.push_back({(draw.receivesShadow ? MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW : 0u) |
                (draw.castsShadow ? MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW : 0u)});
            viewportMaterialIdentities.push_back(MaterialIdentity(app, draw));
        }
    }

    void SetViewportGeometry(MmsDx12ViewportFrameV1& viewport, const Frame& frame,
                             const gpu::Ticket& ticket) {
        if (!ticket.count) return;
        viewport.vertices = skin.OutputResource(ticket);
        viewport.indices = frame.indices.Get();
        if (viewport.slot < frameDataContexts.size()) {
            frameDataContexts[viewport.slot].skinnedVertices = viewport.vertices;
            frameDataContexts[viewport.slot].skinnedVertexCount = ticket.count;
        }
        viewport.vertexCount = ticket.count;
        viewport.vertexStride = sizeof(gpu::Output);
        viewport.indexCount = static_cast<uint32_t>(indices.size());
        viewport.materials = viewportMaterials.data();
        viewport.materialCount = static_cast<uint32_t>(viewportMaterials.size());
        viewport.normalOffset = offsetof(gpu::Output, normal);
        viewport.uvOffset = offsetof(gpu::Output, uv);
        viewport.materialIdentities = viewportMaterialIdentities.data();
    }

    void ReadViewportObjects(MMDApp& app) {
        if (mmeModulationScene != app.SceneGeneration()) {
            mmeObjectModulation = {};
            mmeModulationScene = app.SceneGeneration();
        }
        viewportObjects.clear();
        viewportAssignmentMaterialCounts.clear();
        viewportDrawMaterialCounts.clear();
        viewportCarrierModulations.clear();
        int modelCount = 0, accessoryCount = 0;
        for (int slot = 0; slot < kModelSlotCount; ++slot) modelCount += app.ModelSlot(slot) != nullptr;
        for (int slot = 0; slot < 255; ++slot) accessoryCount += app.AccessorySlot(slot) != nullptr;
        const int split = app.state.accessoryRenderSplitOrder;
        const int beforeModels = std::min(split, accessoryCount);
        for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
            auto* raw = app.ModelSlot(slot);
            mmeObjectModulation[slot].SetOwner(raw, raw ? mdl::Materials(raw) : nullptr);
            if (!raw) continue;
            const auto& model = *mdl::Mdl(raw);
            viewportObjects.push_back({model.path, MMS_DX12_OBJECT_MODEL, slot,
                model.comboSelIndex + beforeModels, -1, -1, model.loadComplete ? MMS_DX12_OBJECT_VISIBLE : 0u});
            const auto materialCount = model.loadComplete ? model.materialCount : 0u;
            mmeObjectModulation[slot].sceneCounts.subsetCount = int32_t(materialCount);
            viewportAssignmentMaterialCounts.push_back(materialCount);
            viewportDrawMaterialCounts.push_back(materialCount);
            auto modulation = neutralModulation;
            if (model.loadComplete && model.physicsMode == 2) {
                const auto* materials = mdl::Materials(raw);
                for (uint32_t material = 0; material < model.materialCount; ++material) {
                    if (!materials[material].faceVertexCount || materials[material].diffuse[3] <= 0) continue;
                    modulation = TextureModulation(raw, material);
                    break;
                }
            }
            viewportCarrierModulations.push_back(modulation);
        }
        for (uint32_t slot = 0; slot < 255; ++slot) {
            const auto* accessory = app.AccessorySlot(slot);
            mmeObjectModulation[kModelSlotCount + slot].SetOwner(accessory, accessory ? accessory->mesh : nullptr);
            if (!accessory) continue;
            const auto order = accessory->order + 1 + (accessory->order < split ? 0 : modelCount);
            viewportObjects.push_back({accessory->sourcePath, MMS_DX12_OBJECT_ACCESSORY, slot, order,
                accessory->parentModel, accessory->parentBone, accessory->visible ? MMS_DX12_OBJECT_VISIBLE : 0u});
            viewportAssignmentMaterialCounts.push_back(0);
            viewportDrawMaterialCounts.push_back(accessory->materialCount);
            mmeObjectModulation[kModelSlotCount + slot].sceneCounts.subsetCount = int32_t(accessory->materialCount);
            viewportCarrierModulations.push_back(neutralModulation);
        }
    }

    CarrierSlots ReadCarrierSlots(MMDApp& app) const {
        CarrierSlots slots;
        std::array<uint8_t, kModelSlotCount + 255> consumed{};
        const auto count = static_cast<uint32_t>(viewportObjects.size());
        plugins::ReadDx12Carriers(app.EnvFileName(), viewportObjects.data(), count, consumed.data());
        for (uint32_t i = 0; i < count; ++i) {
            const auto& object = viewportObjects[i];
            constexpr auto carrier = MMS_DX12_CARRIER_CONSUME | MMS_DX12_CARRIER_KEEP_GEOMETRY;
            if ((consumed[i] != MMS_DX12_CARRIER_CONSUME && consumed[i] != carrier) ||
                !(object.flags & MMS_DX12_OBJECT_VISIBLE)) continue;
            if (object.kind == MMS_DX12_OBJECT_MODEL) slots.models[object.slot] = consumed[i];
            if (object.kind == MMS_DX12_OBJECT_ACCESSORY) slots.accessories[object.slot] = consumed[i];
        }
        return slots;
    }

    static void ReadBoneMatrix(const mdl::BoneRecord& bone, MmsDx12ObjectValueV1& result) {
        auto& api = d3dx::Get();
        d3dx::D3DXMATRIXF translation, combined;
        api.translation(&translation, bone.position[0], bone.position[1], bone.position[2]);
        api.multiply(&combined, &translation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(bone.matInit));
        std::memcpy(result.values, &combined, sizeof(result.values));
        result.flags = MMS_DX12_OBJECT_MATRIX;
    }

    static MmsResult MMS_CALL ReadViewportObject(void* context, uint32_t kind, uint32_t slot,
        const wchar_t* item, int32_t bone, MmsDx12ObjectValueV1* result) noexcept {
        if (!context || !result || result->h.size < sizeof(*result) || bone < -1)
            return MMS_E_ARGUMENT;
        if (result->h.major != 1)
            return kind == MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE || kind == MMS_DX12_OBJECT_SCENE_SAMPLER_STATE
                ? MMS_E_VERSION : MMS_E_ARGUMENT;
        const auto& replay = *static_cast<OffscreenReplay*>(context);
        auto& app = replay.app;
        std::fill_n(result->values, 16, 0.0f);
        for (int i = 0; i < 16; i += 5) result->values[i] = 1.0f;
        result->flags = result->reserved = 0;
        const std::wstring_view name = item ? item : L"";
        try {
            if (kind == MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE || kind == MMS_DX12_OBJECT_SCENE_SAMPLER_STATE) {
                if (GetCurrentThreadId() != replay.samplerThread) return MMS_E_THREAD;
                if (result->h.minor != 0) return MMS_E_VERSION;
                if (item || bone != -1 || result->h.size < sizeof(MmsDx12SamplerStateSnapshotV1))
                    return MMS_E_ARGUMENT;
                MmsDx12SamplerStateSnapshotV1 snapshot{};
                if (kind == MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE) {
                    if (slot) return MMS_E_ARGUMENT;
                    if (!replay.materialSamplers) return MMS_E_NOT_READY;
                    snapshot = *replay.materialSamplers;
                } else {
                    if (!replay.scene || slot >= replay.scene->objectCount) return MMS_E_ARGUMENT;
                    const auto& object = replay.scene->objects[slot];
                    const auto* record = replay.CarrierRecord(object.kind == MMS_DX12_OBJECT_ACCESSORY, object.slot);
                    const auto& records = replay.native.carrierRecords;
                    const auto index = record ? record->draw : records.firstStandardIndex;
                    if (index == SIZE_MAX) return MMS_E_NOT_FOUND;
                    const auto& draw = replay.native.draws[index];
                    const auto mode = record ? record->mode : BodyEffectMode(draw, replay.selfShadow);
                    snapshot = replay.native.DrawSamplerState(app, draw, mode);
                }
                snapshot.base.h = result->h;
                reinterpret_cast<MmsDx12SamplerStateSnapshotV1&>(*result) = snapshot;
                return MMS_OK;
            }
            if (kind == MMS_DX12_OBJECT_MME_LIGHT_CAPTURE) {
                if (slot || !name.empty() || bone != -1 || result->h.size < sizeof(MmsDx12MmeLightCaptureV1))
                    return MMS_E_ARGUMENT;
                const auto header = result->h;
                auto& capture = reinterpret_cast<MmsDx12MmeLightCaptureV1&>(*result);
                capture = replay.native.mmeLightCapture;
                capture.base.h = header;
                return MMS_OK;
            }
            if (kind == MMS_DX12_OBJECT_SCENE_TURN_CONTEXTS) {
                if (slot || !name.empty() || bone != -1 || result->h.size < sizeof(MmsDx12SceneTurnContextsV1))
                    return MMS_E_ARGUMENT;
                if (!replay.afterNestedGeometry) return MMS_E_NOT_READY;
                auto& scopes = reinterpret_cast<MmsDx12SceneTurnContextsV1&>(*result);
                scopes.beforeGeometry = context;
                scopes.afterGeometry = replay.afterNestedGeometry;
                return MMS_OK;
            }
            if (name.empty() && bone == -1) {
                const bool model = kind == MMS_DX12_OBJECT_MODEL && slot < kModelSlotCount;
                const bool accessory = kind == MMS_DX12_OBJECT_ACCESSORY && slot < 255;
                if (model || accessory) {
                    const auto& snapshot = replay.native.mmeObjectModulation[accessory ? kModelSlotCount + slot : slot];
                    if (!snapshot.object) return MMS_E_NOT_FOUND;
                    result->counts = snapshot.sceneCounts;
                    result->modulation = snapshot.sceneModulation;
                    result->flags |= MMS_DX12_OBJECT_MME_MATERIAL;
                    const bool captured = snapshot.sceneColorFrame == replay.native.renderSerial;
                    if (!captured) {
                        result->modulation = {neutralModulation, 0};
                        result->mmeFlags = 0;
                        result->flags |= MMS_DX12_OBJECT_MME_FLAGS;
                    } else {
                        result->mmeColors = snapshot.sceneColors;
                        result->flags |= MMS_DX12_OBJECT_MME_COLORS;
                        result->mmeFlags = snapshot.sceneFlags;
                        result->flags |= MMS_DX12_OBJECT_MME_FLAGS;
                    }
                }
            }
            if (kind == MMS_DX12_OBJECT_LIGHT && slot == 0 && bone == -1) {
                const auto& light = app.SceneLight();
                if (name == L"Direction") {
                    std::copy_n(&replay.native.frameLight.Direction.x, 3, result->values);
                    result->values[3] = 0;
                    return MMS_OK;
                }
                if (name == L"ShadowViewProjection") {
                    std::copy_n(replay.frame.fittedShadowMatrix.data(), 16, result->values);
                    result->flags = MMS_DX12_OBJECT_MATRIX;
                    return MMS_OK;
                }
                const auto* color = name == L"Diffuse" ? &light.Diffuse : name == L"Ambient" ? &light.Ambient :
                    name == L"Specular" ? &light.Specular : nullptr;
                if (!color) return MMS_E_NOT_FOUND;
                std::copy_n(&color->r, 3, result->values);
                result->values[3] = 1.f;
                return MMS_OK;
            }
            if (kind == MMS_DX12_OBJECT_SCENE_BLEND && name.empty() && bone == -1) {
                if (!replay.scene || slot >= replay.scene->objectCount) return MMS_E_ARGUMENT;
                const auto& object = replay.scene->objects[slot];
                const auto* record = replay.CarrierRecord(object.kind == MMS_DX12_OBJECT_ACCESSORY, object.slot);
                const auto& records = replay.native.carrierRecords;
                // A carrier without its own captured block runs in the host's
                // first ordinary draw, the boundary that started the scene walk.
                const auto index = record ? record->draw : records.firstStandardIndex;
                if (index == SIZE_MAX) return MMS_E_NOT_FOUND;
                const auto& draw = replay.native.draws[index];
                const auto phase = std::get<0>(record ? record->order : records.firstStandardDraw);
                const bool shadow = phase == CarrierPhase::ProjectedAccessory || phase == CarrierPhase::ProjectedModel;
                uint32_t flags = 0;
                if (!shadow || app.ProjectedShadowBlendEnabled()) flags |= MMS_DX12_SCENE_BLEND_ENABLED;
                if (!shadow && draw.additive) flags |= MMS_DX12_SCENE_BLEND_DEST_ONE;
                if (TransparentExportActive(&app)) flags |= MMS_DX12_SCENE_BLEND_COVERAGE_ALPHA;
                result->flags = flags;
                return MMS_OK;
            }
            if (kind == MMS_DX12_OBJECT_SCENE_FIXED_STATE && name.empty() && bone == -1) {
                if (!replay.scene || slot >= replay.scene->objectCount || result->h.size < sizeof(MmsDx12SceneFixedStateV1))
                    return MMS_E_ARGUMENT;
                const auto& object = replay.scene->objects[slot];
                const bool accessory = object.kind == MMS_DX12_OBJECT_ACCESSORY;
                const auto& carrier = replay.native.mmeObjectModulation[(accessory ? kModelSlotCount : 0) + object.slot];
                if (carrier.sceneColorFrame != replay.native.renderSerial)
                    return MMS_E_NOT_FOUND;
                auto& snapshot = reinterpret_cast<MmsDx12SceneFixedStateV1&>(*result);
                std::memcpy(snapshot.lightAmbient, &carrier.sceneFixedAmbient, sizeof(snapshot.lightAmbient));
                static_assert(sizeof(result->values) == offsetof(D3DMATERIAL9, Power));
                std::memcpy(result->values, &carrier.sceneFixedMaterial, sizeof(result->values));
                d3dx::D3DXMATRIXF world;
                std::memcpy(&world, replay.scene->world, sizeof(world));
                if (carrier.sceneMode == MMS_DX12_GEOMETRY_SHADOW && replay.projected)
                    d3dx::Get().multiply(&world, reinterpret_cast<const d3dx::D3DXMATRIXF*>(&replay.projected->projection), &world);
                if (accessory && (carrier.sceneMode == MMS_DX12_GEOMETRY_OBJECT || carrier.sceneMode == MMS_DX12_GEOMETRY_SHADOW)) {
                    d3dx::D3DXMATRIXF placement;
                    if (const auto* source = app.AccessorySlot(object.slot)) {
                        EffectAccessoryWorldMatrix(app, *source, &placement.m[0][0]);
                        d3dx::Get().multiply(&world, &placement, &world);
                    }
                }
                std::memcpy(snapshot.world, &world, sizeof(snapshot.world));
                return MMS_OK;
            }
            if (kind == MMS_DX12_OBJECT_MODEL && slot < kModelSlotCount) {
                auto* raw = app.ModelSlot(slot);
                if (!raw) return MMS_E_NOT_FOUND;
                const auto& model = *mdl::Mdl(raw);
                if (bone >= 0) {
                    if (static_cast<uint32_t>(bone) >= model.boneCount) return MMS_E_NOT_FOUND;
                    ReadBoneMatrix(mdl::Bones(raw)[bone], *result);
                } else if (name.empty()) {
                    result->flags |= MMS_DX12_OBJECT_MATRIX;
                } else {
                    for (uint32_t i = 0; i < model.boneCount; ++i) {
                        const auto& entry = mdl::Bones(raw)[i];
                        if (text_encoding::BoneName(entry, false) != name &&
                            text_encoding::BoneName(entry, true) != name) continue;
                        ReadBoneMatrix(entry, *result);
                        return MMS_OK;
                    }
                    for (uint32_t i = 0; i < model.morphCount; ++i) {
                        const auto& entry = mdl::Morphs(raw)[i];
                        if (text_encoding::MorphName(entry, false) != name &&
                            text_encoding::MorphName(entry, true) != name) continue;
                        result->values[12] = entry.value;
                        return MMS_OK;
                    }
                    return MMS_E_NOT_FOUND;
                }
                return MMS_OK;
            }
            if (kind != MMS_DX12_OBJECT_ACCESSORY || slot >= 255 || bone >= 0) return MMS_E_ARGUMENT;
            const auto* accessory = app.AccessorySlot(slot);
            if (!accessory) return MMS_E_NOT_FOUND;
            if (name.empty()) {
                EffectAccessoryWorldMatrix(app, *accessory, result->values);
                result->flags |= MMS_DX12_OBJECT_MATRIX;
                return MMS_OK;
            }
            const auto sameItem = [&](std::wstring_view expected) noexcept {
                return name.size() == expected.size() &&
                    CompareStringOrdinal(name.data(), static_cast<int>(name.size()),
                                         expected.data(), static_cast<int>(expected.size()), TRUE) == CSTR_EQUAL;
            };
            constexpr std::wstring_view position[] = {L"X", L"Y", L"Z"};
            constexpr std::wstring_view rotation[] = {L"Rx", L"Ry", L"Rz"};
            for (int i = 0; i < 3; ++i) {
                if (sameItem(position[i])) { result->values[12] = accessory->position[i]; return MMS_OK; }
                if (sameItem(rotation[i])) { result->values[12] = accessory->rotation[i]; return MMS_OK; }
            }
            if (sameItem(L"XYZ")) std::copy_n(accessory->position, 3, result->values + 12);
            else if (sameItem(L"Rxyz")) std::copy_n(accessory->rotation, 3, result->values + 12);
            else if (sameItem(L"Si")) result->values[12] = accessory->scale * 10.0f;
            else if (sameItem(L"Tr")) result->values[12] = accessory->opacity;
            else return MMS_E_NOT_FOUND;
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    }

    static MmsResult MMS_CALL RecordOffscreen(void* context, const MmsDx12OffscreenPassV1* pass) noexcept {
        if (!context || !pass || pass->h.major != 1 || pass->h.minor != 0 || pass->h.size < sizeof(*pass) ||
            !pass->width || !pass->height || pass->width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            pass->height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            !pass->color.ptr || !pass->depth.ptr || !pass->select || pass->colorFormat == DXGI_FORMAT_UNKNOWN)
            return MMS_E_ARGUMENT;
        auto& replay = *static_cast<OffscreenReplay*>(context);
        const bool isCarrier = (pass->flags & MMS_DX12_OFFSCREEN_PASS_CARRIER) != 0;
        const bool hasTargets = (pass->flags & MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS) != 0;
        if (isCarrier) {
            if (!hasTargets) return MMS_E_ARGUMENT;
            if ((pass->objectKind != MMS_DX12_OBJECT_MODEL && pass->objectKind != MMS_DX12_OBJECT_ACCESSORY) ||
                pass->objectSlot >= (pass->objectKind == MMS_DX12_OBJECT_MODEL ? kModelSlotCount : 255u))
                return MMS_E_ARGUMENT;
        }
        MmsDx12OffscreenPassV1 validated = *pass;
        if (hasTargets) {
            const auto& targets = validated.targets;
            const auto& color = targets.colors[0];
            const auto& depth = targets.depth;
            if (!color.resource || !depth.resource || color.view.ptr != pass->color.ptr || depth.view.ptr != pass->depth.ptr ||
                color.width != pass->width || color.height != pass->height ||
                color.format != pass->colorFormat || depth.format != pass->depthFormat ||
                !std::isfinite(validated.clearDepth) || validated.clearDepth < 0.f || validated.clearDepth > 1.f ||
                !std::all_of(std::begin(validated.clearColor), std::end(validated.clearColor), [](float c) { return std::isfinite(c); }))
                return MMS_E_ARGUMENT;
            SceneTargetSelection validate{replay.native.Device(), color, depth};
            if (SceneTargetSelection::Set(&validate, targets) != MMS_OK) return MMS_E_ARGUMENT;
            validated.targets = validate.active;
        } else if (pass->depthFormat != DXGI_FORMAT_D32_FLOAT) return MMS_E_ARGUMENT;
        if (replay.frame.recordingOffscreen) return MMS_E_BUSY;
        if (!replay.vertices) return MMS_OK;
        if (!replay.scene || !replay.worldViewProjection || !replay.worldView) return MMS_E_NOT_READY;
        replay.frame.recordingOffscreen = true;
        struct Guard { bool& recording; ~Guard() { recording = false; } } guard{replay.frame.recordingOffscreen};
        try { return replay.native.DrawOffscreen(replay, validated); }
        catch (...) { return MMS_E_FAILED; }
    }

    MmsResult DrawOffscreen(OffscreenReplay& replay, const MmsDx12OffscreenPassV1& pass) {
        auto& frame = replay.frame;
        auto* commands = replay.scene->commands;
        const bool hasTargets = (pass.flags & MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS) != 0;
        const bool isCarrier = (pass.flags & MMS_DX12_OFFSCREEN_PASS_CARRIER) != 0;
        if (!frame.offscreenConstantsReady) {
            UploadGeometryConstants(frame.offscreenConstants,
                GeometryConstants(replay.app, *replay.worldViewProjection, *replay.worldView,
                    replay.scene->world, replay.scene->view, replay.scene->projection,
                    width, height, replay.selfShadow));
            frame.offscreenConstantsReady = true;
        }
        if (hasTargets) {
            const auto retain = [&](const MmsDx12GeometrySurfaceV1& target) {
                if (!target.resource) return;
                Check12(Frame::Retain(&frame, target.resource), "retain offscreen attachment");
                Check12(Frame::Retain(&frame, target.heap), "retain offscreen attachment view");
            };
            const auto& targets = pass.targets;
            for (unsigned i = 0; i < targets.colorCount; ++i) retain(targets.colors[i]);
            retain(targets.depth);
            BindSceneTargetViews(commands, targets);
        } else {
            SetScriptViewport(commands, pass.width, pass.height);
            commands->OMSetRenderTargets(1, &pass.color, FALSE, &pass.depth);
        }
        SetGeometryHeaps(frame, commands);
        commands->SetGraphicsRootSignature(drawRoot.Get());
        const auto geometry = replay.vertices->GetGPUVirtualAddress();
        commands->SetGraphicsRootShaderResourceView(0, geometry);
        commands->SetGraphicsRootShaderResourceView(3, geometry);
        commands->SetGraphicsRootShaderResourceView(15, frame.geometrySource);
        BindShadow(commands, replay.slot);
        const D3D12_INDEX_BUFFER_VIEW index{frame.indices->GetGPUVirtualAddress(),
            static_cast<UINT>(indices.size() * sizeof(uint32_t)), DXGI_FORMAT_R32_UINT};
        commands->IASetIndexBuffer(&index);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        GeometryBatch batch{Device(), anisoPointMipSupported};
        batch.uploadOwner = this;
        batch.uploadFrame = &frame;
        batch.script.submit = GeometryBatch::SubmitScript;
        batch.script.scene = replay.scene;
        if (hasTargets) {
            const auto& targets = pass.targets;
            std::copy_n(targets.colors, targets.colorCount, batch.script.colors);
            batch.script.depth = targets.depth;
            std::copy_n(pass.clearColor, 4, batch.script.clearColor);
            batch.script.clearDepth = pass.clearDepth;
        } else {
            batch.script.colors[0] = {nullptr, nullptr, pass.color, pass.colorFormat, pass.width, pass.height, {1, 0}};
            batch.script.depth = {nullptr, nullptr, pass.depth, pass.depthFormat, pass.width, pass.height, {1, 0}};
            const auto clear = replay.app.state.blackBackgroundEnabled ? 0.f : 1.f;
            std::fill_n(batch.script.clearColor, 3, clear);
            batch.script.clearColor[3] = batch.script.clearDepth = 1.f;
        }
        const bool shadows = replay.selfShadow;
        const auto* projected = (pass.flags & MMS_DX12_OFFSCREEN_PASS_SHADOW) ? replay.projected : nullptr;
        const auto prepareProjected = [&] {
            if (frame.offscreenProjectedConstantsReady) return;
            UploadGroundConstants(frame.offscreenProjectedConstants,
                GeometryConstants(replay.app, *replay.worldViewProjection, *replay.worldView,
                    replay.scene->world, replay.scene->view, replay.scene->projection,
                    pass.width, pass.height, shadows), *projected);
            frame.offscreenProjectedConstantsReady = true;
        };
        if (isCarrier) {
            const bool accessory = pass.objectKind == MMS_DX12_OBJECT_ACCESSORY;
            const auto* record = replay.CarrierRecord(accessory, pass.objectSlot);
            if (!record) return MMS_OK;
            const auto& draw = draws[record->draw];
            const auto mode = record->mode;
            const auto* shadow = mode == MMS_DX12_GEOMETRY_SHADOW ? projected : nullptr;
            const bool edge = mode == MMS_DX12_GEOMETRY_EDGE;
            const auto hull = replay.app.antialiasing.outlineHull;
            const unsigned pipelineIndex = GeometryPipelineIndex(draw, edge && hull == antialias::OutlineHull::Silhouette, hull);
            const auto& pipeline = SceneGeometryPipeline(pipelineIndex, pass.targets).desc;
            MmsDx12OffscreenDrawV1 payload{};
            payload.h = {sizeof(payload), 1, 0};
            payload.identity = MaterialIdentity(replay.app, draw);
            payload.material = MaterialData(draw, shadow);
            payload.pipeline = &pipeline;
            payload.flags = MMS_DX12_OFFSCREEN_SCENE_TARGETS | (draw.alpha ? MMS_DX12_OFFSCREEN_TRANSPARENT : 0u);
            payload.program = batch.Program(replay.app, draw, mode);
            payload.script = batch.script;
            payload.uniforms = UniformContext(replay.app);
            payload.state = shadow ? shadow->DrawState(pipeline.DSVFormat) : IdentityDrawState();
            payload.gpu = GpuUniformContext(batch, draw, shadow != nullptr);
            payload.modulation = draw.modulation;
            std::copy_n(draw.fxEdgeColor, 4, payload.edgeColor);
            if (shadow) ReadGroundShadowColor(draw, *shadow, payload.groundShadowColor);
            payload.mmeColors = ReadMmeMaterialColors(replay.app, draw, mode, shadow);
            payload.counts = mmeObjectModulation[(accessory ? kModelSlotCount : 0) + draw.modelSlot].sceneCounts;
            payload.mmeModulation = CaptureMmeModulation(draw, mode);
            payload.submitExtended = GeometryBatch::SubmitExtended;
            ComPtr<ID3D12PipelineState> replacement;
            const auto samplerState = DrawSamplerState(replay.app, draw, mode);
            SamplerSelection samplerScope(payload.script.scene, samplerState);
            const auto selected = pass.select(pass.user, &payload, replacement.GetAddressOf());
            if (selected == MMS_E_NOT_FOUND && !batch.ready) return MMS_OK;
            if (selected != MMS_OK || (bool(replacement) == batch.ready)) return MMS_E_FAILED;
            if (shadow) prepareProjected();
            const auto constants = shadow ? frame.offscreenProjectedConstants->GetGPUVirtualAddress() +
                shadow->constantsByDraw[record->draw] * constantStride : frame.offscreenConstants->GetGPUVirtualAddress() +
                (record->draw * 2 + unsigned(edge)) * constantStride;
            BindDrawTextures(commands, draw, replay.slot, shadow != nullptr);
            DrawMaterialGeometry(frame, replay.slot, commands, draw, batch, constants, std::move(replacement), nullptr);
            return MMS_OK;
        }
        const ScenePipeline* groundPipeline = nullptr;
        if (projected) {
            prepareProjected();
            groundPipeline = &GroundShadowPipeline(SceneGeometryPipeline(1, pass.targets).desc, projected->blend, true);
        }
        const int accessorySplit = replay.app.AccessoryRenderSplitOrder();
        for (const auto phase : drawPhases) {
            if ((!projected && phase < DrawPhase::Opaque) ||
                (phase == DrawPhase::Edge && !(pass.flags & MMS_DX12_OFFSCREEN_PASS_EDGE))) continue;
            const bool shadowAccessories = phase == DrawPhase::ProjectedAccessory;
            const size_t count = shadowAccessories ? projected->accessoryDraws.size() : draws.size();
            for (size_t ordinal = 0; ordinal < count; ++ordinal) {
                const size_t i = shadowAccessories ? projected->accessoryDraws[ordinal] : ordinal;
                const auto& draw = draws[i];
                const bool edge = phase == DrawPhase::Edge;
                const bool ground = ProjectedPhase(phase);
                const bool transparent = !ground && !edge && draw.alpha;
                if (!EligibleDraw(draw, phase, projected, accessorySplit)) continue;
                const unsigned pipelineIndex = GeometryPipelineIndex(draw, edge, replay.app.antialiasing.outlineHull);
                auto pipeline = ground ? groundPipeline->desc :
                    hasTargets ? SceneGeometryPipeline(pipelineIndex, pass.targets).desc : drawPipelines[pipelineIndex];
                if (!hasTargets) {
                    pipeline.NumRenderTargets = 1;
                    pipeline.RTVFormats[0] = pass.colorFormat;
                    pipeline.SampleDesc = {1, 0};
                    pipeline.DSVFormat = pass.depthFormat;
                }
                const auto mode = ground ? MMS_DX12_GEOMETRY_SHADOW : edge ? MMS_DX12_GEOMETRY_EDGE :
                    BodyEffectMode(draw, shadows);
                MmsDx12OffscreenDrawV1 payload{};
                payload.h = {sizeof(payload), 1, 0};
                payload.identity = MaterialIdentity(replay.app, draw);
                payload.material = MaterialData(draw, ground ? projected : nullptr);
                payload.pipeline = &pipeline;
                payload.flags = (transparent ? MMS_DX12_OFFSCREEN_TRANSPARENT : 0u) |
                    (hasTargets ? MMS_DX12_OFFSCREEN_SCENE_TARGETS : 0u);
                payload.program = batch.Program(replay.app, draw, mode);
                payload.script = batch.script;
                payload.uniforms = UniformContext(replay.app);
                payload.state = ground ? projected->DrawState(pipeline.DSVFormat) : IdentityDrawState();
                payload.gpu = GpuUniformContext(batch, draw, ground);
                payload.modulation = draw.modulation;
                if (edge) std::copy_n(draw.fxEdgeColor, 4, payload.edgeColor);
                if (ground) ReadGroundShadowColor(draw, *projected, payload.groundShadowColor);
                payload.mmeColors = ReadMmeMaterialColors(replay.app, draw, mode, ground ? projected : nullptr);
                payload.counts = draw.counts;
                payload.mmeModulation = CaptureMmeModulation(draw, mode);
                payload.submitExtended = GeometryBatch::SubmitExtended;
                ComPtr<ID3D12PipelineState> replacement;
                const auto samplerState = DrawSamplerState(replay.app, draw, mode);
                SamplerSelection samplerScope(payload.script.scene, samplerState);
                const auto selected = pass.select(pass.user, &payload, replacement.GetAddressOf());
                if (selected == MMS_E_NOT_FOUND && !batch.ready) continue;
                if (selected != MMS_OK || (bool(replacement) == batch.ready)) return MMS_E_FAILED;
                const auto hostConstants = ground ? frame.offscreenProjectedConstants->GetGPUVirtualAddress() +
                    projected->constantsByDraw[i] * constantStride : frame.offscreenConstants->GetGPUVirtualAddress() +
                    (i * 2 + unsigned(edge)) * constantStride;
                BindDrawTextures(commands, draw, replay.slot, ground);
                if (ground) commands->OMSetStencilRef(payload.state.stencilRef);
                DrawMaterialGeometry(frame, replay.slot, commands, draw, batch, hostConstants, std::move(replacement), nullptr);
                if (ground) commands->OMSetStencilRef(0);
            }
        }
        return MMS_OK;
    }

    struct SceneTargetSelection {
        ID3D12Device* device;
        MmsDx12GeometrySurfaceV1 baseColor, baseDepth;
        MmsDx12SceneTargetsV1 active{};
        ID3D12Resource* hostColor = nullptr;
        std::vector<MmsDx12PostprocessImageV1> postprocessImages;
        Native* native = nullptr;
        Frame* frame = nullptr;
        bool mainStencil = false;

        static MmsResult ReadDepthTransfer(void* context, DXGI_FORMAT format, DXGI_SAMPLE_DESC samples,
                                          MmsDx12DepthTransferV1* out) {
            auto* native = static_cast<SceneTargetSelection*>(context)->native;
            return native ? native->ReadClassicDepthTransfer(format, samples, out) : MMS_E_NOT_READY;
        }

        static MmsResult RequestMainStencil(void* context) noexcept {
            auto& self = *static_cast<SceneTargetSelection*>(context);
            if (!self.native || !self.native->sampleIndex) return MMS_E_UNSUPPORTED;
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
                1u << self.native->sampleIndex, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
            if (FAILED(self.device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &quality, sizeof(quality))) ||
                !quality.NumQualityLevels) return MMS_E_UNSUPPORTED;
            self.mainStencil = true;
            return MMS_OK;
        }

        static MmsResult ReadAssetCommands(void* context, MmsDx12GeometryAssetCommandsV1* out) noexcept {
            auto& self = *static_cast<SceneTargetSelection*>(context);
            if (!self.native || !self.frame) return MMS_E_NOT_READY;
            return self.native->BorrowAssetCommands(*self.frame, out);
        }

        static MmsResult ReadAssignmentMaterialCounts(void* context, MmsSpan* out) noexcept {
            const auto* native = static_cast<SceneTargetSelection*>(context)->native;
            if (!native) return MMS_E_NOT_READY;
            const auto& counts = native->viewportAssignmentMaterialCounts;
            *out = {counts.data(), counts.size(), sizeof(uint32_t), 1};
            return MMS_OK;
        }

        static MmsResult ReadCarrierTextureModulations(void* context, MmsSpan* out) noexcept {
            const auto* native = static_cast<SceneTargetSelection*>(context)->native;
            if (!native) return MMS_E_NOT_READY;
            const auto& values = native->viewportCarrierModulations;
            *out = {values.data(), values.size(), sizeof(MmsDx12TextureModulationV1), 1};
            return MMS_OK;
        }

        static MmsResult ReadDrawMaterialCounts(void* context, MmsSpan* out) noexcept {
            const auto* native = static_cast<SceneTargetSelection*>(context)->native;
            if (!native) return MMS_E_NOT_READY;
            const auto& counts = native->viewportDrawMaterialCounts;
            *out = {counts.data(), counts.size(), sizeof(uint32_t), 1};
            return MMS_OK;
        }

        static bool Contains(const MmsDx12SceneTargetsV1& targets, ID3D12Resource* resource) noexcept {
            return targets.depth.resource == resource ||
                std::any_of(targets.colors, targets.colors + targets.colorCount,
                    [resource](const auto& color) { return color.resource == resource; });
        }

        static MmsResult SetPostprocessImages(void* context, const MmsDx12ViewportFrameV1& frame,
            const MmsDx12PostprocessImageV1* images, uint32_t count) noexcept {
            auto& self = *static_cast<SceneTargetSelection*>(context);
            for (uint32_t i = 0; i < count; ++i) {
                const auto& image = images[i];
                if (!OwnsScriptResource(self.device, image.resource) || image.resource == frame.color ||
                    image.resource == frame.depth || Contains(self.active, image.resource)) return MMS_E_ARGUMENT;
                const auto desc = image.resource->GetDesc();
                if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1 ||
                    desc.SampleDesc.Count != 1 || (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
                    image.format == DXGI_FORMAT_UNKNOWN) return MMS_E_ARGUMENT;
                D3D12_FEATURE_DATA_FORMAT_SUPPORT support{image.format};
                if (FAILED(self.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
                    !(support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) ||
                    !(support.Support1 & (D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)))
                    return MMS_E_ARGUMENT;
            }
            try {
                std::vector<MmsDx12PostprocessImageV1> accepted;
                if (count) accepted.assign(images, images + count);
                for (const auto& image : accepted) {
                    const auto result = frame.retain(frame.lifetime, image.resource);
                    if (result != MMS_OK) return result;
                }
                self.postprocessImages.swap(accepted);
                return MMS_OK;
            } catch (const std::bad_alloc&) {
                return MMS_E_MEMORY;
            } catch (...) {
                return MMS_E_FAILED;
            }
        }

        static MmsResult Set(void* context, const MmsDx12SceneTargetsV1& requested) {
            if (requested.h.major != 1 || requested.h.size < sizeof(requested) ||
                !requested.colorCount || requested.colorCount > 4) return MMS_E_ARGUMENT;
            auto& self = *static_cast<SceneTargetSelection*>(context);
            auto candidate = requested;
            if (!candidate.colors[0].resource && !candidate.colors[0].view.ptr && !candidate.colors[0].heap)
                candidate.colors[0] = self.baseColor;
            if (!candidate.depth.resource && !candidate.depth.view.ptr && !candidate.depth.heap)
                candidate.depth = self.baseDepth;
            const auto& first = candidate.colors[0];
            for (unsigned i = 0; i < candidate.colorCount; ++i) {
                auto& color = candidate.colors[i];
                if (i && !color.resource && !color.view.ptr && !color.heap) {
                    color = {};
                    continue;
                }
                if ((!color.resource && i != 0) || !ValidateScriptSurface(self.device, color, self.baseColor, false) ||
                    color.samples.Count != first.samples.Count || color.samples.Quality != first.samples.Quality ||
                    color.width != first.width || color.height != first.height) return MMS_E_ARGUMENT;
                if (self.hostColor && color.resource == self.hostColor &&
                    (i || color.view.ptr != self.baseColor.view.ptr)) return MMS_E_ARGUMENT;
                for (unsigned j = 0; j < i; ++j)
                    if (color.view.ptr == candidate.colors[j].view.ptr ||
                        SameScriptColor(self.device, color, candidate.colors[j])) return MMS_E_ARGUMENT;
            }
            const auto& depth = candidate.depth;
            if (!ValidateScriptSurface(self.device, depth, self.baseDepth, true) ||
                depth.samples.Count != first.samples.Count || depth.samples.Quality != first.samples.Quality ||
                depth.width < first.width || depth.height < first.height) return MMS_E_ARGUMENT;
            if (std::any_of(self.postprocessImages.begin(), self.postprocessImages.end(),
                [&](const auto& image) { return Contains(candidate, image.resource); })) return MMS_E_ARGUMENT;
            if (self.hostColor && first.resource == self.hostColor) candidate.colors[0] = self.baseColor;
            std::fill(std::begin(candidate.colors) + candidate.colorCount, std::end(candidate.colors),
                MmsDx12GeometrySurfaceV1{});
            self.active = candidate;
            return MMS_OK;
        }
    };

    const ScenePipeline& SceneGeometryPipeline(unsigned index, const MmsDx12SceneTargetsV1& targets) {
        constexpr unsigned Grid = 12;
        std::array<DXGI_FORMAT, 4> formats{};
        for (unsigned i = 0; i < targets.colorCount; ++i) formats[i] = targets.colors[i].format;
        const auto samples = targets.colors[0].samples;
        const auto key = std::make_tuple(index, targets.colorCount, formats, targets.depth.format, samples.Count, samples.Quality);
        if (const auto found = scenePipelines.find(key); found != scenePipelines.end()) return found->second;
        ScenePipeline result{index == Grid ? gridPipeline : drawPipelines[index], {}};
        if (index != Grid) {
            if (!scenePixelShader) scenePixelShader = Compile(kNativeShader, "psColor", "ps_5_1");
            result.desc.PS = {scenePixelShader->GetBufferPointer(), scenePixelShader->GetBufferSize()};
        }
        result.desc.NumRenderTargets = targets.colorCount;
        std::fill(std::begin(result.desc.RTVFormats), std::end(result.desc.RTVFormats), DXGI_FORMAT_UNKNOWN);
        std::copy_n(formats.begin(), targets.colorCount, result.desc.RTVFormats);
        result.desc.DSVFormat = targets.depth.format;
        result.desc.SampleDesc = samples;
        for (unsigned i = 1; i < targets.colorCount; ++i) {
            result.desc.BlendState.RenderTarget[i] = result.desc.BlendState.RenderTarget[0];
            if (formats[i] == DXGI_FORMAT_UNKNOWN)
                result.desc.BlendState.RenderTarget[i].RenderTargetWriteMask = 0;
        }
        auto stock = result.desc;
        stock.BlendState.IndependentBlendEnable = TRUE;
        for (unsigned i = 1; i < targets.colorCount; ++i)
            stock.BlendState.RenderTarget[i].RenderTargetWriteMask = 0;
        Check12(Device()->CreateGraphicsPipelineState(&stock, IID_PPV_ARGS(&result.pso)), "native scene target PSO");
        return scenePipelines.emplace(key, std::move(result)).first->second;
    }

    const ScenePipeline& MainStencilPipeline(unsigned index, const MmsDx12GeometrySurfaceV1& depth) {
        if (const auto found = mainStencilPipelines.find(index); found != mainStencilPipelines.end()) return found->second;
        ScenePipeline pipeline{index < drawPipelines.size() ? drawPipelines[index] : gridPipeline, {}};
        pipeline.desc.DSVFormat = depth.format;
        pipeline.desc.SampleDesc = depth.samples;
        Check12(Device()->CreateGraphicsPipelineState(&pipeline.desc, IID_PPV_ARGS(&pipeline.pso)),
            "native multisample stencil PSO");
        return mainStencilPipelines.emplace(index, std::move(pipeline)).first->second;
    }

#include "d3d12_native_projected_depth.inc"

    const ScenePipeline& GroundShadowPipeline(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& base, bool blend, bool redirected) {
        std::array<DXGI_FORMAT, 4> formats{};
        std::copy_n(base.RTVFormats, base.NumRenderTargets, formats.begin());
        const auto key = std::make_tuple(base.NumRenderTargets, formats, base.DSVFormat,
            base.SampleDesc.Count, base.SampleDesc.Quality, blend, redirected);
        if (const auto found = projectedPipelines.find(key); found != projectedPipelines.end()) return found->second;

        ScenePipeline result{base, {}};
        auto& desc = result.desc;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        desc.DepthStencilState.StencilEnable = mms::dx12::GetDepthFormats(desc.DSVFormat).hasStencil;
        if (desc.DepthStencilState.StencilEnable) {
            desc.DepthStencilState.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                D3D12_STENCIL_OP_REPLACE, D3D12_COMPARISON_FUNC_GREATER};
            desc.DepthStencilState.BackFace = desc.DepthStencilState.FrontFace;
        }
        for (unsigned i = 0; i < desc.NumRenderTargets; ++i)
            desc.BlendState.RenderTarget[i].BlendEnable = i == 0 && blend;
        auto stock = desc;
        if (redirected) for (unsigned i = 1; i < stock.NumRenderTargets; ++i)
            stock.BlendState.RenderTarget[i].RenderTargetWriteMask = 0;
        Check12(Device()->CreateGraphicsPipelineState(&stock, IID_PPV_ARGS(&result.pso)), "native projected shadow PSO");
        return projectedPipelines.emplace(key, std::move(result)).first->second;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE NullColorView(UINT samples) const {
        auto handle = rtvs->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += (samples > 1 ? 14u : 9u) * rtvStep;
        return handle;
    }

    void BindSceneTargetViews(ID3D12GraphicsCommandList* commands, const MmsDx12SceneTargetsV1& targets) {
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 4> handles{};
        const auto nullView = NullColorView(targets.colors[0].samples.Count);
        for (unsigned i = 0; i < targets.colorCount; ++i)
            handles[i] = targets.colors[i].view.ptr ? targets.colors[i].view : nullView;
        commands->OMSetRenderTargets(targets.colorCount, handles.data(), FALSE, &targets.depth.view);
        SetScriptViewport(commands, targets.colors[0].width, targets.colors[0].height);
    }

    std::array<D3D12_RESOURCE_BARRIER, 4> BindSceneTargets(Frame& frame, const MmsDx12SceneTargetsV1& targets,
                                                           unsigned& barrierCount) {
        constexpr auto sampled = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        std::array<D3D12_RESOURCE_BARRIER, 4> barriers{};
        for (unsigned i = 0; i < targets.colorCount; ++i) {
            const auto& color = targets.colors[i];
            if (!color.resource) continue;
            Check12(Frame::Retain(&frame, color.resource), "retain scene color target");
            Check12(Frame::Retain(&frame, color.heap), "retain scene color target view");
            barriers[barrierCount++] = Barrier(color.resource, sampled, D3D12_RESOURCE_STATE_RENDER_TARGET,
                ScriptColorSubresource(Device(), color));
        }
        if (targets.depth.resource) {
            Check12(Frame::Retain(&frame, targets.depth.resource), "retain scene depth target");
            Check12(Frame::Retain(&frame, targets.depth.heap), "retain scene depth target view");
        }
        if (barrierCount) frame.list->ResourceBarrier(barrierCount, barriers.data());
        BindSceneTargetViews(frame.list.Get(), targets);
        return barriers;
    }

    uint32_t RasterFlags() const noexcept {
        return MMS_DX12_RASTER_GPU_DEPTH_CLEAR | MMS_DX12_RASTER_MULTISAMPLE_TARGETS | (useSrgbResolve ? MMS_DX12_RASTER_SRGB_RESOLVE : 0u);
    }

    bool EnsureFrameTlas(const FrameDataContext& ctx) noexcept {
        if (raytracingTier < static_cast<uint32_t>(D3D12_RAYTRACING_TIER_1_1) || !ctx.commands) return false;
        auto& f = frames[ctx.slot];
        if (f.rtTlas && f.rtTlasSerial == renderSerial && f.rtInstanceCount > 0) return true;
        ID3D12Resource* skinnedVertices = ctx.skinnedVertices;
        if (!f.indices || !skinnedVertices || viewportMaterials.empty() || ctx.skinnedVertexCount == 0) return false;
        try {
            ComPtr<ID3D12Device5> dxrDevice;
            ComPtr<ID3D12GraphicsCommandList4> dxrCmd;
            if (FAILED(Device()->QueryInterface(IID_PPV_ARGS(&dxrDevice))) ||
                FAILED(ctx.commands->QueryInterface(IID_PPV_ARGS(&dxrCmd)))) return false;

            std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms;
            geoms.reserve(viewportMaterials.size());
            const auto vertexBase = skinnedVertices->GetGPUVirtualAddress();
            const auto indexBase = f.indices->GetGPUVirtualAddress();
            for (const auto& mat : viewportMaterials) {
                if (mat.indexCount < 3) continue;
                D3D12_RAYTRACING_GEOMETRY_DESC g{};
                g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                g.Flags = (mat.flags & MMS_DX12_VIEWPORT_MATERIAL_ALPHA)
                    ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE
                    : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                g.Triangles.VertexBuffer.StartAddress = vertexBase;
                g.Triangles.VertexBuffer.StrideInBytes = sizeof(gpu::Output);
                g.Triangles.VertexCount = ctx.skinnedVertexCount;
                g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                g.Triangles.IndexBuffer = indexBase + UINT64(mat.firstIndex) * sizeof(uint32_t);
                g.Triangles.IndexCount = mat.indexCount;
                g.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
                geoms.push_back(g);
            }
            if (geoms.empty()) return false;

            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bottom{};
            bottom.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            bottom.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            bottom.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
            bottom.Inputs.NumDescs = static_cast<UINT>(geoms.size());
            bottom.Inputs.pGeometryDescs = geoms.data();

            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC top{};
            top.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
            top.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            top.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
            top.Inputs.NumDescs = 1;

            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bottomInfo{}, topInfo{};
            dxrDevice->GetRaytracingAccelerationStructurePrebuildInfo(&bottom.Inputs, &bottomInfo);
            dxrDevice->GetRaytracingAccelerationStructurePrebuildInfo(&top.Inputs, &topInfo);
            if (!bottomInfo.ResultDataMaxSizeInBytes || !topInfo.ResultDataMaxSizeInBytes) return false;

            Buffer(f.rtBlas, bottomInfo.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            Buffer(f.rtTlas, topInfo.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            Buffer(f.rtScratch, std::max(bottomInfo.ScratchDataSizeInBytes, topInfo.ScratchDataSizeInBytes),
                D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

            D3D12_RAYTRACING_INSTANCE_DESC inst{};
            inst.Transform[0][0] = inst.Transform[1][1] = inst.Transform[2][2] = 1.f;
            inst.InstanceMask = 0xFF;
            inst.AccelerationStructure = f.rtBlas->GetGPUVirtualAddress();
            Upload(f.rtInstance, &inst, sizeof(inst));

            bottom.DestAccelerationStructureData = f.rtBlas->GetGPUVirtualAddress();
            bottom.ScratchAccelerationStructureData = f.rtScratch->GetGPUVirtualAddress();
            top.DestAccelerationStructureData = f.rtTlas->GetGPUVirtualAddress();
            top.ScratchAccelerationStructureData = f.rtScratch->GetGPUVirtualAddress();
            top.Inputs.InstanceDescs = f.rtInstance->GetGPUVirtualAddress();

            D3D12_RESOURCE_BARRIER uav{};
            uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            dxrCmd->BuildRaytracingAccelerationStructure(&bottom, 0, nullptr);
            dxrCmd->ResourceBarrier(1, &uav);
            dxrCmd->BuildRaytracingAccelerationStructure(&top, 0, nullptr);
            uav.UAV.pResource = f.rtTlas.Get();
            dxrCmd->ResourceBarrier(1, &uav);

            f.rtTlasSerial = renderSerial;
            f.rtInstanceCount = 1;
            return true;
        } catch (...) {
            return false;
        }
    }

    static MmsResult MMS_CALL QueryFrameData(void* context, const char* dataId,
                                             void* outStruct, uint32_t outSize) noexcept {
        if (!context || !dataId || !*dataId) return MMS_E_ARGUMENT;
        const auto& ctx = *static_cast<const FrameDataContext*>(context);
        if (!ctx.owner || !ctx.app || ctx.slot >= ctx.owner->frames.size()) return MMS_E_ARGUMENT;
        const bool probe = (outStruct == nullptr && outSize == 0);
        if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
        auto& self = *ctx.owner;
        const unsigned slot = ctx.slot;
        const auto validateHeader = [&](uint32_t expectedSize) -> MmsResult {
            if (outSize != expectedSize) return MMS_E_ARGUMENT;
            const auto* header = static_cast<const MmsHeader*>(outStruct);
            if (header->size != expectedSize || header->major != 1 || header->minor != 0)
                return MMS_E_VERSION;
            return MMS_OK;
        };

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_GRAVITY) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameGravityDataV1)); vr != MMS_OK) return vr;
            float applied[3]{};
            const auto* physics = ctx.app->Physics();
            const bool hasWorld = physics && physics->world;
            if (hasWorld) {
                const auto& gravity = physics->world->getGravity();
                for (unsigned axis = 0; axis < 3; ++axis) applied[axis] = float(gravity[axis]);
            }
            auto& out = *static_cast<MmsDx12FrameGravityDataV1*>(outStruct);
            return dx12_detail::FillFrameGravityData(ctx.app->GravityDirection(), ctx.app->GravityMagnitude(),
                ctx.app->GravityNoise(), ctx.app->GravityNoiseEnabled() != 0, hasWorld ? applied : nullptr, out)
                ? MMS_OK : MMS_E_FAILED;
        }

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_TEMPORAL) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameTemporalDataV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameTemporalDataV1*>(outStruct);
            out = {};
            out.h = {sizeof(out), 1, 0};
            const auto& aa = self.aaFrames[slot];
            const bool hasPrev = self.aaSamples > 0;
            const unsigned prevSlot = hasPrev ? self.aaLastSlot : slot;
            const auto& prevAa = self.aaFrames[prevSlot];
            const auto& prevFrame = self.frames[prevSlot];
            if (!hasPrev) out.flags |= MMS_DX12_FRAME_TEMPORAL_DISCONTINUITY;
            if (self.aaEnabled && aa.motion) {
                out.flags |= MMS_DX12_FRAME_TEMPORAL_MOTION_VECTORS;
                out.motionVectors = aa.motion.Get();
                out.motionFormat = aa.motion->GetDesc().Format;
                out.motionState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            }
            if (hasPrev && prevAa.resolved) {
                out.flags |= MMS_DX12_FRAME_TEMPORAL_HISTORY_COLOR;
                out.historyColor = prevAa.resolved.Get();
                out.historyColorFormat = prevAa.resolved->GetDesc().Format;
                out.historyColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            }
            if (hasPrev && (prevFrame.resolvedDepth || prevFrame.depth)) {
                ID3D12Resource* histDepth = prevFrame.resolvedDepth ? prevFrame.resolvedDepth.Get() : prevFrame.depth.Get();
                out.flags |= MMS_DX12_FRAME_TEMPORAL_HISTORY_DEPTH;
                out.historyDepth = histDepth;
                out.historyDepthFormat = histDepth->GetDesc().Format;
                out.historyDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            }
            auto* previousVertices = hasPrev ? self.skin.OutputResource(prevAa.vertexTicket) : nullptr;
            if (previousVertices && prevAa.vertexCount > 0) {
                out.flags |= MMS_DX12_FRAME_TEMPORAL_PREVIOUS_VERTICES;
                out.previousVertices = previousVertices;
                out.previousVertexCount = prevAa.vertexCount;
                out.previousVertexStride = sizeof(gpu::Output);
            }
            if (hasPrev) {
                out.flags |= MMS_DX12_FRAME_TEMPORAL_PREVIOUS_MATRICES;
                std::memcpy(out.previousWorldViewProjection, &prevAa.camera, sizeof(out.previousWorldViewProjection));
                std::memcpy(out.previousView, &prevAa.view, sizeof(out.previousView));
            }
            out.jitterOffset[0] = aa.jitter[0];
            out.jitterOffset[1] = aa.jitter[1];
            out.previousJitterOffset[0] = prevAa.jitter[0];
            out.previousJitterOffset[1] = prevAa.jitter[1];
            return MMS_OK;
        }

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_SHADOW) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameShadowDataV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameShadowDataV1*>(outStruct);
            out = {};
            out.h = {sizeof(out), 1, 0};
            const auto& sf = self.shadowFrames[slot];
            if (self.hasShadowGeometry && sf.depth && sf.size > 0) {
                out.flags |= MMS_DX12_FRAME_SHADOW_SELF_MAP | MMS_DX12_FRAME_SHADOW_MATRIX;
                out.selfShadowMap = sf.depth.Get();
                out.shadowMapFormat = sf.depth->GetDesc().Format;
                out.shadowMapState = shadowRead;
                out.shadowWidth = sf.size;
                out.shadowHeight = sf.size;
                std::copy_n(self.frames[slot].fittedShadowMatrix.data(), 16, out.shadowViewProjection);
            }
            if (ctx.app->GroundShadowEnabled()) {
                out.flags |= MMS_DX12_FRAME_SHADOW_GROUND;
                const auto mat = ctx.app->ProjectedShadowMaterial();
                out.groundShadowColor[0] = mat.Diffuse.r;
                out.groundShadowColor[1] = mat.Diffuse.g;
                out.groundShadowColor[2] = mat.Diffuse.b;
                out.groundShadowColor[3] = mat.Diffuse.a;
            }
            return MMS_OK;
        }

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_RAYTRACING) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameRaytracingDataV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameRaytracingDataV1*>(outStruct);
            out = {};
            out.h = {sizeof(out), 1, 0};
            out.raytracingTier = self.raytracingTier;
            if (self.raytracingTier >= static_cast<uint32_t>(D3D12_RAYTRACING_TIER_1_1)) {
                out.flags |= MMS_DX12_FRAME_RT_INLINE;
                if (self.EnsureFrameTlas(ctx)) {
                    const auto& f = self.frames[slot];
                    out.flags |= MMS_DX12_FRAME_RT_TLAS;
                    out.tlas = f.rtTlas.Get();
                    out.tlasGpuAddress = f.rtTlas->GetGPUVirtualAddress();
                    out.instanceCount = f.rtInstanceCount;
                }
            }
            return MMS_OK;
        }

        // Forward d3d12_native does not produce deferred G-Buffer / linearized depth targets.
        // Return MMS_E_UNSUPPORTED for MMS_DX12_FRAME_DATA_GBUFFER so callers cleanly detect it.

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_TEXTURES) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameTextureStateV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameTextureStateV1*>(outStruct);
            out = {};
            out.h = {sizeof(out), 1, 0};
            out.textureCacheRevision = self.textureCacheRevision;
            return MMS_OK;
        }

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_LAYER) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameLayerV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameLayerV1*>(outStruct);
            char requestedName[MMS_DX12_FRAME_LAYER_NAME_MAX]{};
            std::memcpy(requestedName, out.name, sizeof(requestedName));
            requestedName[MMS_DX12_FRAME_LAYER_NAME_MAX - 1] = '\0';
            return plugins::QueryDx12FrameLayer(requestedName, out);
        }

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_LAYERS) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameLayerListV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameLayerListV1*>(outStruct);
            return plugins::QueryDx12FrameLayers(out);
        }

        return MMS_E_UNSUPPORTED;
    }

    void DescribeViewportSnapshot(MmsDx12ViewportFrameV1& scene, MMDApp& app, Frame& frame, unsigned slot,
                                  const float world[16], const D3DMATRIX& view, const D3DMATRIX& projection,
                                  const D3DMATRIX& wvp, const MmsDx12VideoSampleInfoV1* sample,
                                  ID3D12GraphicsCommandList* activeCommands = nullptr) {
        scene.h = {sizeof(scene), 1, 0};
        scene.deviceGeneration = generation;
        scene.rasterFlags = RasterFlags();
        scene.device = Device(); scene.slot = slot; scene.width = width; scene.height = height;
        scene.color = frame.color.Get(); scene.projectPath = app.EnvFileName();
        scene.lifetime = &frame; scene.retain = Frame::Retain;
        std::memcpy(scene.worldViewProjection, &wvp, sizeof(scene.worldViewProjection));
        std::copy_n(app.LightDirection(), 3, scene.lightDirection);
        std::copy_n(&app.SceneLight().Ambient.r, 3, scene.lightColor);
        std::memcpy(scene.world, world, sizeof(scene.world));
        std::memcpy(scene.view, &view, sizeof(scene.view));
        std::memcpy(scene.projection, &projection, sizeof(scene.projection));
        scene.objects = viewportObjects.data();
        scene.objectCount = static_cast<uint32_t>(viewportObjects.size());
        scene.readObject = ReadViewportObject;
        frameDataContexts[slot] = {this, &app, slot, activeCommands, nullptr, 0};
        scene.frameDataContext = &frameDataContexts[slot];
        scene.queryData = QueryFrameData;
        if (sample) {
            scene.isVideoExport = 1;
            scene.sceneRevision = sample->sceneRevision;
            scene.outputFrame = sample->outputFrame;
            scene.sampleIndex = sample->sampleIndex;
            scene.timelineFrame = sample->timelineFrame;
            scene.timelineSeconds = sample->timelineSeconds;
        }
    }

    bool Render(MMDApp* app,const float world[16], const VideoSampleInput* video = nullptr,
                bool nonblocking = false) {
        const bool prepareOnWorker = nonblocking && !LegacyMmeLoaded();
        const bool holdPlayback = prepareOnWorker && ViewportPlaybackSample::CanHold(*app);
        const auto wake = holdPlayback ? updates::PlaybackViewportWake(app) : updates::ViewportWorkWake{};
        preparationWorker.SetCompletion(wake.window ? std::function<void()>([wake] { wake.Post(); }) : nullptr);
        const bool paused = !app->PlaybackActive();
        const ViewportBonePreparation::Pose* preparedBones = nullptr;
        // The snapshot is an optimisation the frame never waits for (see
        // ViewportBonePreparation::Poll), so every interactive frame may try to
        // reuse one - including paused frames whose physics pose keeps moving.
        const bool asyncBones = prepareOnWorker && !app->state.depthDeviceEnabled;
        const bool bonesReady = !asyncBones || bonePreparation.Poll(*app, preparedBones);
        const bool viewportPass = video ? videoViewportPass : plugins::HasDx12ViewportPass();
        const bool layerProducers = plugins::HasDx12LayerProducers();
        plugins::ClearDx12FrameLayers();
        const bool selectMaterial = plugins::HasDx12MaterialSelectors();
        stockSamplerWrites.clear();
        samplerSnapshot = {};
        if (viewportPass || layerProducers || selectMaterial) {
            samplerSnapshot = CaptureNativeSamplerState(app->Renderer()->device);
            ReadViewportObjects(*app);
        }
        const auto carriers = viewportPass ? ReadCarrierSlots(*app) : CarrierSlots{};
        const auto indexSources = ModelIndexSources(*app, carriers);
        const ViewportIndexPreparation::Topology* topology = nullptr;
        const bool indicesReady = !nonblocking || indexPreparation.Poll(indexSources, topology);
        const double cacheSeconds = video ? video->timelineSeconds : app->PlaybackActive() ?
            app->PlaybackCursorSeconds() : double(app->CurrentFrame()) / playback_timing::kTimelineFps;
        auto scene = DescribeGeometry(app, carriers, cacheSeconds);
        const bool rebuildGeometry = scene.simulated || scene.stamp != geometryStamp ||
            scene.patches != vertexPatches || scene.accessorySamples != accessorySampleRevisions || !geometryRevision;
        bool preparedVertices = false;
        bool verticesReady = true;
        const bool editFrame = paused && !holdPlayback;
        // During continuous playback after initial geometry is built, apply morphs
        // in-place on the render thread instead of deep-copying >100 MB of vertex
        // and morph tables through GpuVertexSnapshot and deferring the frame.
        const bool asyncPlaybackGeometry = holdPlayback && !geometryRevision;
        if (prepareOnWorker && rebuildGeometry && (asyncPlaybackGeometry || (paused && !scene.simulated)))
            verticesReady = vertexPreparation.Poll(*app, indexSources, scene.stamp, preparedVertices,
                                                   editFrame, editFrame && !rebuiltGeometryLastFrame);
        else
            vertexPreparation.DiscardCompleted();
        rebuiltGeometryLastFrame = rebuildGeometry;
        const bool ready = bonesReady && indicesReady && verticesReady;
        pendingPlaybackSample = holdPlayback && !ready ? ViewportPlaybackSample::Capture(*app)
                                                       : ViewportPlaybackSample{};
        if (!ready) return false;
        // Resize only once this frame really renders and presents. A layout
        // change (model/panel switch, window resize) changes the presentation
        // rectangle; Resize() then recreates the swapchain and blanks the flip
        // child until the next Present. With asynchronous preparation a deferred
        // frame could leave that blank -- an unpainted window showing black,
        // because the GDI painter never covers the presentation rectangle -- for
        // hundreds of milliseconds. Deferring the resize together with the frame
        // keeps the previously presented image on screen instead.
        historySubmission = {};
        bool viewportRecorded = false;
        Resize(app,video);
        frameLight = app->SceneLight();
        const bool editing = !video && !app->PlaybackActive();
        const float timeline = video ? static_cast<float>(video->timelineSeconds) : EffectTimelineSeconds(*app);
        const auto now = MmeEffectClock::Clock::now();
        const auto& snapshot = video ? HostMmeOutputEffectClock().Sample(now, timeline, video->outputFrame)
            : HostMmeEffectClock().SampleFrame(now, timeline, editing);
        std::copy(snapshot.begin(), snapshot.end(), effectClocks.values);
        const auto videoInfo = video ? MmsDx12VideoSampleInfoV1{uint64_t(video->outputFrame) + 1,
            video->outputFrame, video->sampleIndex, video->timelineFrame, video->timelineSeconds}
            : MmsDx12VideoSampleInfoV1{};
        const auto* sampleInfo = video ? &videoInfo : nullptr;
        const unsigned slot=video ? (lastSlot + 1) % unsigned(frames.size()) : swap->GetCurrentBackBufferIndex();
        auto& f=frames[slot];Wait(f.done);f.uploads.clear();
        PublishFrameTiming(f);
        f.ClearRetained();
        f.renderSerial = ++renderSerial;
        const bool captureMesh = meshCapture.active && !video;
        meshCaptureFrame = {};
        Check12(f.allocator->Reset(),"native allocator reset");Check12(f.list->Reset(f.allocator.Get(),nullptr),"native list reset");
        struct CaptureListCleanup {
            Frame& frame;
            ID3D12GraphicsCommandList* openList = nullptr;
            ~CaptureListCleanup() {
                if (openList) openList->Close();
                if (frame.assetListOpen && frame.assetList) {
                    frame.assetList->Close();
                    frame.assetListOpen = false;
                }
            }
        } captureCleanup{f, f.list.Get()};
        plugins::Dx12ReadbackHost::Frame readback(Device(), skin.Queue(), generation, f.renderSerial, f.list.Get(), f.allocator.Get());
        const bool timed = !video && StartFrameTiming(f);
        const UINT timingIndex = slot * 4;
        if (accessoryScreen) {
            const auto desc = accessoryScreen->GetDesc();
            if (desc.Width != width || desc.Height != height) accessoryScreen.Reset();
        }
        accessoryUsesScreen = false;
        Gather(app,world,f,slot,preparedBones,indexSources,topology,carriers,scene,rebuildGeometry,preparedVertices,cacheSeconds);
        // Offline accumulation is owned by the viewport pass. Editor TAA
        // would feed earlier output frames back into its finished image.
        if (!video) AaPrepare(app,f);
        if (!video) PrepareHud(app,f,slot,world);
        const auto accessoryState = CaptureAccessoryState(*app);
        const bool outlines = std::any_of(draws.begin(), draws.end(), [](const Draw& draw) { return draw.edge && !draw.carrierOnly; });
        const auto frameDelta=static_cast<long long>(app->CurrentFrame())-aaFrame;
        const auto aaTopoRev = (topology && topology->indices.size() == indices.size())
            ? topology->revision : 0;
        const bool aaIndicesChanged = aaTopoRev != 0
            ? (aaIndexRevision != aaTopoRev)
            : (aaIndexRevision != 0 || aaIndices != indices);
        if(aaSamples&&(aaLastSlot==slot || frameDelta<0 || (frameDelta>8&&!app->PlaybackActive()) ||
            aaIndicesChanged || aaBackground!=(app->state.blackBackgroundEnabled!=0) ||
            aaWireframe!=(app->WireframeRenderingEnabled()!=0) || aaOutlines!=outlines ||
            aaAccessoryState!=accessoryState))aaSamples=0;
        aaFrame=app->CurrentFrame();
        if (aaTopoRev != 0) {
            aaIndexRevision = aaTopoRev;
        } else {
            aaIndexRevision = 0;
            aaIndices = indices;
        }
        aaBackground=app->state.blackBackgroundEnabled;aaWireframe=app->WireframeRenderingEnabled();
        aaOutlines=outlines;aaAccessoryState=accessoryState;
        const unsigned pipelineIndex=aaEnabled?4:sampleIndex;
        D3DMATRIX view{},projection{},wv{},wvp{};app->Renderer()->device->GetTransform(D3DTS_VIEW,&view);app->Renderer()->device->GetTransform(D3DTS_PROJECTION,&projection);
        auto& api=d3dx::Get();api.Load();api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(&wv),reinterpret_cast<const d3dx::D3DXMATRIXF*>(world),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&view));
        api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(&wvp),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&wv),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&projection));
        gpu::Ticket ticket;const bool geometry=!packed.vertices.empty()&&!indices.empty();
        f.geometrySource = 0;
        const bool sorting=!captureMesh && static_cast<const MMDApp&>(*app).TransparentMaterialSortPrecision()!=TransparentSortPrecision::Off;
        if(geometry){if(!skin.Submit(packed.vertices,packed.bones,packed.materials,packed.parameters,ticket,
            timed ? timestampHeap.Get() : nullptr, timingIndex))throw std::runtime_error(skin.Error());
            f.geometrySource = skin.InputResource(ticket)->GetGPUVirtualAddress();
            // The sort pass writes the destination indices each frame. Keep
            // its immutable source upload while the complete model topology matches.
            const auto indexRevision = topology && topology->indices.size() == indices.size()
                ? topology->revision : 0;
            if (!indexRevision || f.uploadedModelIndexRevision != indexRevision) {
                Upload(f.sourceIndices, indices.data(), indices.size() * sizeof(indices.front()));
                f.uploadedModelIndexRevision = indexRevision;
            }
            if(Buffer(f.indices,indices.size()*4,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) { f.indicesReady=false; f.syncedIndexRevision=0; }
            if (sorting || !f.indicesReady || !indexRevision || f.syncedIndexRevision != indexRevision) {
                if(f.indicesReady){auto b=Barrier(f.indices.Get(),kSceneIndices,D3D12_RESOURCE_STATE_COPY_DEST);f.list->ResourceBarrier(1,&b);}
                f.list->CopyBufferRegion(f.indices.Get(),0,f.sourceIndices.Get(),0,indices.size()*4);
                const auto state=sorting?SortTransparent(f,ticket,wv):D3D12_RESOURCE_STATE_COPY_DEST;
                auto b=Barrier(f.indices.Get(),state,kSceneIndices);f.list->ResourceBarrier(1,&b);
                f.indicesReady=true;
                f.syncedIndexRevision = sorting ? 0 : indexRevision;
            }
            if (plugins::HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN)) {
                auto* deformVertices = skin.OutputResource(ticket);
                if (deformVertices && ticket.count) {
                    deformerRanges.clear();
                    for (const auto& draw : draws) {
                        if (draw.accessory || draw.carrierOnly || !draw.count) continue;
                        auto it = std::find_if(deformerRanges.begin(), deformerRanges.end(),
                            [&](const MmsDx12DeformerRangeV1& r) { return r.modelSlot == draw.modelSlot; });
                        if (it == deformerRanges.end()) {
                            MmsDx12DeformerRangeV1 r{};
                            r.vertexOffset = draw.vertexBase;
                            r.indexOffset = draw.first;
                            r.indexCount = draw.count;
                            r.modelSlot = draw.modelSlot;
                            deformerRanges.push_back(r);
                        } else {
                            const uint32_t begin = (std::min)(it->indexOffset, draw.first);
                            const uint32_t end = (std::max)(it->indexOffset + it->indexCount, draw.first + draw.count);
                            it->indexOffset = begin;
                            it->indexCount = end - begin;
                            it->vertexOffset = (std::min)(it->vertexOffset, draw.vertexBase);
                        }
                    }
                    std::sort(deformerRanges.begin(), deformerRanges.end(),
                        [](const MmsDx12DeformerRangeV1& a, const MmsDx12DeformerRangeV1& b) {
                            return a.vertexOffset < b.vertexOffset;
                        });
                    for (size_t ri = 0; ri < deformerRanges.size(); ++ri) {
                        const uint32_t nextBase = (ri + 1u < deformerRanges.size())
                            ? deformerRanges[ri + 1u].vertexOffset : ticket.count;
                        deformerRanges[ri].vertexCount = nextBase > deformerRanges[ri].vertexOffset
                            ? (nextBase - deformerRanges[ri].vertexOffset) : 0u;
                    }
                    const int curTimeline = video ? video->timelineFrame : app->CurrentFrame();
                    const bool discontinuity = !hasLastDeformerTimeline ||
                        curTimeline < lastDeformerTimelineFrame ||
                        (curTimeline - lastDeformerTimelineFrame) > 2;
                    const double dt = (hasLastDeformerTimeline && !discontinuity)
                        ? (std::max)(0.0, cacheSeconds - lastDeformerTimeSeconds) : 0.0;
                    lastDeformerTimelineFrame = curTimeline;
                    lastDeformerTimeSeconds = cacheSeconds;
                    hasLastDeformerTimeline = true;

                    auto toUav = Barrier(deformVertices, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                         D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    f.list->ResourceBarrier(1, &toUav);

                    MmsDx12DeformerFrameV1 gpuDeform{};
                    gpuDeform.h = {sizeof(gpuDeform), 1, 0};
                    gpuDeform.device = Device();
                    gpuDeform.commands = f.list.Get();
                    gpuDeform.vertexBuffer = deformVertices;
                    gpuDeform.indexBuffer = f.indices.Get();
                    gpuDeform.vertexCount = ticket.count;
                    gpuDeform.vertexStride = sizeof(gpu::Output);
                    gpuDeform.normalOffset = offsetof(gpu::Output, normal);
                    gpuDeform.uvOffset = offsetof(gpu::Output, uv);
                    gpuDeform.indexCount = static_cast<uint32_t>(indices.size());
                    gpuDeform.rangeCount = static_cast<uint32_t>(deformerRanges.size());
                    gpuDeform.frameSerial = f.renderSerial;
                    gpuDeform.deviceGeneration = generation;
                    gpuDeform.timelineFrame = curTimeline;
                    gpuDeform.flags = discontinuity ? MMS_DX12_DEFORMER_DISCONTINUITY : 0u;
                    gpuDeform.timeSeconds = cacheSeconds;
                    gpuDeform.deltaSeconds = dt;
                    gpuDeform.ranges = deformerRanges.empty() ? nullptr : deformerRanges.data();
                    gpuDeform.retainContext = &f;
                    gpuDeform.retainResource = Frame::Retain;
                    plugins::EvaluateGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN, gpuDeform);

                    auto toSrv = Barrier(deformVertices, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    f.list->ResourceBarrier(1, &toSrv);
                }
            }
        }
        const bool selfShadow=(app->PlaybackActive() || app->UsesViewportTool()) &&
            app->state.selfShadowEnabled && app->SelfShadowMode()>0;
        const bool shadowGeometry = geometry && selfShadow && hasShadowGeometry;
        PrepareShadowCoverage(*app, f, slot, ticket, shadowGeometry, world, view, projection);
        const auto projected = GroundProjection(*app, view);
        if (projected) for (unsigned i = 0; i < 3; ++i)
            Descriptor(nullptr, f, ProjectedTextureStart + slot * 3 + i);
        const int shadowMode=selfShadow?app->SelfShadowMode():0;
        const bool adaptiveShadow=selfShadow && app->AdaptiveShadowResolution();
        const bool shadowFilterEnhanced=selfShadow && app->ShadowFilterEnhanced();
        if(lastShadowMode!=shadowMode || lastAdaptiveShadow!=adaptiveShadow || lastShadowFilterEnhanced!=shadowFilterEnhanced){
            aaSamples=0;
            lastShadowMode=shadowMode;
            lastAdaptiveShadow=adaptiveShadow;
            lastShadowFilterEnhanced=shadowFilterEnhanced;
        }
        auto viewportRtv=rtvs->GetCPUDescriptorHandleForHeapStart();viewportRtv.ptr+=slot*rtvStep;
        auto dsv=dsvs->GetCPUDescriptorHandleForHeapStart();dsv.ptr+=slot*Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        const bool alphaVideo = video && (video->mode & (MMS_DX12_VIDEO_EXPORT_ALPHA |
            MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA | MMS_DX12_VIDEO_EXPORT_STILL_ALPHA));
        const float c = alphaVideo || app->state.blackBackgroundEnabled ? 0.f : 1.f;
        const float clear[4]{c, c, c, alphaVideo ? 0.f : 1.f};
        if (viewportPass) {
            CaptureSceneCarriers(*app, carriers);
            CaptureCarrierDrawRecords(*app, shadowGeometry);
            CaptureMmeLight(*app, f, world, view);
        }
        if (viewportPass && plugins::HasDx12FramePrepare(video != nullptr)) {
            MmsDx12ViewportFrameV1 prepare{};
            DescribeViewportSnapshot(prepare, *app, f, slot, world, view, projection, wvp, sampleInfo);
            const auto depthView = sampleIndex ? SingleSampleDepthView(f, slot) : dsv;
            prepare.depth = sampleIndex ? f.resolvedDepth.Get() : f.depth.Get();
            prepare.colorRtv = viewportRtv;
            OffscreenReplay context{*this, *app, f, nullptr, slot};
            prepare.offscreen = &context;
            MmsDx12SceneStateV1 initial{
                {prepare.color, rtvs.Get(), viewportRtv, DXGI_FORMAT_B8G8R8A8_UNORM, width, height, {1, 0}},
                {prepare.depth, dsvs.Get(), depthView, DXGI_FORMAT_D32_FLOAT, width, height, {1, 0}}};
            std::copy(std::begin(clear), std::end(clear), initial.clearColor);
            initial.clearDepth = 1.f;
            SceneTargetSelection preparation{Device(), initial.color, initial.depth};
            preparation.native = this;
            preparation.frame = &f;
            const plugins::Dx12SceneTargetSink targets{&preparation, nullptr, initial, nullptr,
                SceneTargetSelection::ReadAssetCommands, SceneTargetSelection::ReadAssignmentMaterialCounts,
                SceneTargetSelection::ReadCarrierTextureModulations, SceneTargetSelection::ReadDrawMaterialCounts,
                nullptr, f.depth->GetDesc().SampleDesc, SceneTargetSelection::ReadDepthTransfer, &app->samplerDefaults};
            pluginUsed |= plugins::PrepareDx12ViewportFrame(prepare, effectClocks, &targets, sampleInfo) == MMS_OK;
        }
        PrepareShadow(*app, f, slot, ticket, shadowGeometry,
            world, view, projection, wvp, wv);
        auto& aa=aaFrames[slot];
        auto& previous=aaFrames[aaSamples?aaLastSlot:slot];
        auto* previousVertices = (aaEnabled && aaSamples && geometry && previous.vertexCount == ticket.count)
            ? skin.OutputResource(previous.vertexTicket) : nullptr;
        const bool motionValid = previousVertices != nullptr;
        const D3DMATRIX motionWvp=wvp;
        aa.jitter[0]=aa.jitter[1]=0;
        if(aaEnabled&&!captureMesh&&AaTemporalMode(aaAlgorithm)) {
            const auto halton=[](unsigned n,unsigned base){float value=0,weight=1;while(n){weight/=base;value+=weight*(n%base);n/=base;}return value;};
            const bool taa=aaAlgorithm==antialias::Algorithm::Taa;
            const float phase=aaSamples%2?-.25f:.25f;
            aa.jitter[0]=(taa?halton(aaSamples%8+1,2)-.5f:phase)/width;
            aa.jitter[1]=(taa?halton(aaSamples%8+1,3)-.5f:phase)/height;
            for(int i=0;i<4;++i){wvp.m[i][0]+=2*aa.jitter[0]*wvp.m[i][3];wvp.m[i][1]-=2*aa.jitter[1]*wvp.m[i][3];}
        }
        auto b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);f.list->ResourceBarrier(1,&b);
        auto rtv=viewportRtv;rtv.ptr+=(sampleIndex?3:0)*rtvStep;
        f.list->ClearRenderTargetView(rtv,clear,0,nullptr);
        D3D12_CPU_DESCRIPTOR_HANDLE motionRtv{}, outlineRtv{};
        f.list->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);if(aaEnabled) {
            D3D12_RESOURCE_BARRIER aaTargets[]={
                Barrier(aa.motion.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET),
                Barrier(aa.outlineMask.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET)};
            f.list->ResourceBarrier(2,aaTargets);
            motionRtv=AaRtv(aa.motion.Get(),slot*16+15);
            outlineRtv=AaRtv(aa.outlineMask.Get(),slot*16+14);
            const float zero[4]{};
            f.list->ClearRenderTargetView(motionRtv,zero,0,nullptr);
            f.list->ClearRenderTargetView(outlineRtv,zero,0,nullptr);
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[]={rtv,motionRtv,outlineRtv};f.list->OMSetRenderTargets(3,targets,FALSE,&dsv);
        }else f.list->OMSetRenderTargets(1,&rtv,FALSE,&dsv);
        D3D12_VIEWPORT vp{0,0,float(width),float(height),0,1};D3D12_RECT rect{0,0,LONG(width),LONG(height)};f.list->RSSetViewports(1,&vp);f.list->RSSetScissorRects(1,&rect);
        SceneTargetSelection sceneSelection{Device(),
            {nullptr, nullptr, viewportRtv, DXGI_FORMAT_B8G8R8A8_UNORM, width, height, {1, 0}},
            {nullptr, nullptr, dsv, DXGI_FORMAT_D32_FLOAT, width, height, {1, 0}}};
        unsigned sceneTransitions = 0;
        std::array<D3D12_RESOURCE_BARRIER, 4> sceneBarriers{};
        bool layerListRecorded = false;
        uint32_t layerRequestNextFrame = 0;
        if (layerProducers) {
            if (geometry) DescribeViewportMaterials(*app);
            OpenList(f, f.layerList);
            MmsDx12ViewportFrameV1 layerFrame{};
            DescribeViewportSnapshot(layerFrame, *app, f, slot, world, view, projection, wvp, sampleInfo, f.layerList.Get());
            layerFrame.commands = f.layerList.Get();
            layerFrame.depth = f.depth.Get();
            layerFrame.colorRtv = rtv;
            if (geometry) SetViewportGeometry(layerFrame, f, ticket);
            std::memcpy(layerFrame.unjitteredWorldViewProjection, &motionWvp, sizeof(motionWvp));
            if (!sampleInfo) {
                layerFrame.sceneRevision = ViewportSceneRevision(layerFrame, app->CurrentFrame(), sorting,
                                                                 app->PlaybackActive() || captureEnabled, accessoryState);
            }
            layerFrame.requestNextFrame = &layerRequestNextFrame;
            const MmsSpan layerStyles{viewportMaterialStyles.data(), viewportMaterialStyles.size(),
                sizeof(MmsDx12ViewportMaterialStyleV1), 1};
            const MmsSpan layerShadows{viewportMaterialShadows.data(), viewportMaterialShadows.size(),
                sizeof(MmsDx12ViewportMaterialShadowV1), 1};
            const auto layerResult = plugins::RecordDx12LayerProducers(
                layerFrame, effectClocks, layerStyles, layerShadows, sampleInfo);
            Check12(Device()->GetDeviceRemovedReason(), "native layer producer device removed");
            const auto layerClosed = f.layerList->Close();
            if (layerResult == MMS_OK && SUCCEEDED(layerClosed)) {
                layerListRecorded = true;
                pluginUsed = true;
            } else if (FAILED(layerClosed)) {
                f.layerList.Reset();
            }
        }
        if (viewportPass) {
            if (geometry) DescribeViewportMaterials(*app);
            else {
                viewportMaterials.clear();
                viewportMaterialStyles.clear();
                viewportMaterialShadows.clear();
                viewportMaterialIdentities.clear();
            }
            auto* preprocessDepth = f.depth.Get();
            if (sampleIndex) {
                sceneSelection.baseDepth.view = SingleSampleDepthView(f, slot);
                preprocessDepth = f.resolvedDepth.Get();
                f.list->ClearDepthStencilView(sceneSelection.baseDepth.view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
                f.list->ClearRenderTargetView(viewportRtv, clear, 0, nullptr);
            }
            MmsDx12ViewportFrameV1 preprocess{};
            DescribeViewportSnapshot(preprocess, *app, f, slot, world, view, projection, wvp, sampleInfo, f.list.Get());
            preprocess.commands = f.list.Get(); preprocess.depth = preprocessDepth; preprocess.colorRtv = viewportRtv;
            if (geometry) SetViewportGeometry(preprocess, f, ticket);
            OffscreenReplay preprocessScene{*this, *app, f, preprocess.vertices, slot, &preprocess, &motionWvp, &wv, selfShadow,
                projected ? &*projected : nullptr, true};
            auto completedTurn = preprocessScene;
            completedTurn.beforeSceneGeometry = false;
            preprocessScene.afterNestedGeometry = &completedTurn;
            preprocess.offscreen = &preprocessScene;
            preprocess.recordOffscreen = RecordOffscreen;
            sceneSelection.hostColor = f.color.Get();
            MmsDx12SceneStateV1 initial{sceneSelection.baseColor, sceneSelection.baseDepth};
            initial.color.resource = sceneSelection.hostColor;
            initial.color.heap = rtvs.Get();
            initial.depth.resource = preprocessDepth;
            initial.depth.heap = dsvs.Get();
            std::copy(std::begin(clear), std::end(clear), initial.clearColor);
            initial.clearDepth = 1.f;
            sceneSelection.native = this;
            sceneSelection.frame = &f;
            const plugins::Dx12SceneTargetSink targets{&sceneSelection, SceneTargetSelection::Set, initial,
                SceneTargetSelection::SetPostprocessImages, SceneTargetSelection::ReadAssetCommands,
                SceneTargetSelection::ReadAssignmentMaterialCounts, SceneTargetSelection::ReadCarrierTextureModulations,
                SceneTargetSelection::ReadDrawMaterialCounts, SceneTargetSelection::RequestMainStencil,
                f.depth->GetDesc().SampleDesc, SceneTargetSelection::ReadDepthTransfer, &app->samplerDefaults};
            const auto result = plugins::RecordDx12ViewportPreprocess(preprocess, effectClocks, &targets, sampleInfo);
            pluginUsed |= result == MMS_OK;
            if (result != MMS_OK) {
                sceneSelection.active = {};
                sceneSelection.postprocessImages.clear();
                sceneSelection.mainStencil = false;
            }
            if (sceneSelection.active.colorCount) {
                sceneBarriers = BindSceneTargets(f, sceneSelection.active, sceneTransitions);
                rtv = viewportRtv;
                wvp = motionWvp;
                aaSamples = 0;
            } else if (aaEnabled) {
                const D3D12_CPU_DESCRIPTOR_HANDLE targets[]{rtv,motionRtv,outlineRtv};
                f.list->OMSetRenderTargets(3,targets,FALSE,&dsv);
            } else f.list->OMSetRenderTargets(1,&rtv,FALSE,&dsv);
            if (!sceneSelection.active.colorCount) {
                f.list->RSSetViewports(1,&vp);f.list->RSSetScissorRects(1,&rect);
            }
        }
        const auto& sceneTargets = sceneSelection.active;
        const bool redirected = sceneTargets.colorCount != 0;
        const auto drawWidth = redirected ? sceneTargets.colors[0].width : width;
        const auto drawHeight = redirected ? sceneTargets.colors[0].height : height;
        bool stockViewport = false;
        const auto setStockViewport = [&](bool stock) {
            if (stockViewport != stock) {
                SetScriptViewport(f.list.Get(), drawWidth, drawHeight, stock ? .5f : 0.f);
                stockViewport = stock;
            }
        };
        const bool mainStencil = !redirected && sceneSelection.mainStencil;
        MmsDx12GeometrySurfaceV1 mainDepth{f.depth.Get(), dsvs.Get(), dsv,
            DXGI_FORMAT_D32_FLOAT, width, height, {1u << sampleIndex, 0}};
        if (mainStencil) {
            const auto source = MmsDx12GeometrySurfaceV1{f.resolvedDepth.Get(), dsvs.Get(),
                sceneSelection.baseDepth.view, DXGI_FORMAT_D32_FLOAT, width, height, {1, 0}};
            mainDepth = StencilDepth(f.mainStencil, mainDepth);
            CopyProjectedDepth(f.list.Get(), 6 + slot, source, mainDepth);
            f.list->ClearDepthStencilView(mainDepth.view, D3D12_CLEAR_FLAG_STENCIL, 1.f, 0, 0, nullptr);
            f.list->OMSetRenderTargets(1, &rtv, FALSE, &mainDepth.view);
        }
        const auto drawGroundGrid = [&] {
            if (!app->GroundGridEnabled()) return;
            setStockViewport(true);
            auto* grid = redirected ? SceneGeometryPipeline(12, sceneTargets).pso.Get() :
                mainStencil ? MainStencilPipeline(static_cast<unsigned>(drawPipelines.size()) + pipelineIndex, mainDepth).pso.Get() :
                gridPso[pipelineIndex].Get();
            f.list->SetPipelineState(grid);
            f.list->SetGraphicsRootSignature(gridRoot.Get());
            f.list->SetGraphicsRootShaderResourceView(0,gridVertices->GetGPUVirtualAddress());
            f.list->SetGraphicsRoot32BitConstants(1,16,&wvp,0);
            f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
            f.list->DrawInstanced(static_cast<UINT>(kGroundGrid.size()),1,0,0);
        };
        if (!geometry) drawGroundGrid();
        if (captureMesh) BeginMeshCaptureFrame(f.list.Get());
        if (geometry) {
            auto value = GeometryConstants(*app, wvp, wv, world, &view._11, &projection._11,
                drawWidth, drawHeight, selfShadow);
            value.flags[2] = motionValid ? 1.f : 0.f;
            value.flags[3] = aaEnabled && !redirected ? 1.f : 0.f;
            std::memcpy(value.previousWvp, motionValid ? &previous.camera : &motionWvp, sizeof(motionWvp));
            std::memcpy(value.motionWvp, &motionWvp, sizeof(motionWvp));
            std::memcpy(value.previousWv, motionValid ? &previous.view : &wv, sizeof(wv));
            UploadGeometryConstants(f.constants, value);
            if (projected) UploadGroundConstants(f.projectedConstants, value, *projected);
            const auto bindGeometry = [&] {
                SetGeometryHeaps(f, f.list.Get());
                f.list->SetGraphicsRootSignature(drawRoot.Get());
                auto* vertices = skin.OutputResource(ticket);
                f.list->SetGraphicsRootShaderResourceView(0, vertices->GetGPUVirtualAddress());
                f.list->SetGraphicsRootShaderResourceView(15, f.geometrySource);
                BindShadow(f.list.Get(), slot);
                f.list->SetGraphicsRootShaderResourceView(3, (motionValid ? previousVertices : vertices)->GetGPUVirtualAddress());
                const D3D12_INDEX_BUFFER_VIEW index{f.indices->GetGPUVirtualAddress(), UINT(indices.size() * 4), DXGI_FORMAT_R32_UINT};
                f.list->IASetIndexBuffer(&index);
                f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            };
            bindGeometry();
            if (selectMaterial) f.materialPipelines.reserve(draws.size());
            GeometryBatch batch{Device(), anisoPointMipSupported};
            batch.uploadOwner = this;
            batch.uploadFrame = &f;
            MmsDx12ViewportFrameV1 materialScene{};
            OffscreenReplay materialContext{*this, *app, f, nullptr, slot};
            if (selectMaterial) {
                materialScene.h = {sizeof(materialScene), 1, 0};
                materialScene.rasterFlags = RasterFlags();
                materialScene.objects = viewportObjects.data();
                materialScene.objectCount = static_cast<uint32_t>(viewportObjects.size());
                materialScene.readObject = ReadViewportObject;
                materialScene.offscreen = &materialContext;
                std::copy_n(app->LightDirection(), 3, materialScene.lightDirection);
                std::memcpy(materialScene.worldViewProjection, &wvp, sizeof(materialScene.worldViewProjection));
                std::memcpy(materialScene.world, world, sizeof(materialScene.world));
                std::memcpy(materialScene.view, &view, sizeof(materialScene.view));
                std::memcpy(materialScene.projection, &projection, sizeof(materialScene.projection));
                batch.script.scene = &materialScene;
                batch.script.submit = GeometryBatch::SubmitScript;
                if (redirected) {
                    std::copy_n(sceneTargets.colors, sceneTargets.colorCount, batch.script.colors);
                    if (!batch.script.colors[0].resource) {
                        batch.script.colors[0].resource = f.color.Get();
                        batch.script.colors[0].heap = rtvs.Get();
                    }
                    batch.script.depth = sceneTargets.depth;
                } else {
                    const auto& pipeline = drawPipelines[pipelineIndex * 12];
                    auto* drawColor = sampleIndex ? f.multisampleColor.Get() : f.color.Get();
                    batch.script.colors[0] = {drawColor, rtvs.Get(), rtv, pipeline.RTVFormats[0], width, height, pipeline.SampleDesc};
                    if (aaEnabled) {
                        batch.script.colors[1] = {nullptr, nullptr, motionRtv, pipeline.RTVFormats[1], width, height, pipeline.SampleDesc};
                        batch.script.colors[2] = {nullptr, nullptr, outlineRtv, pipeline.RTVFormats[2], width, height, pipeline.SampleDesc};
                    }
                    batch.script.depth = mainStencil ? mainDepth : MmsDx12GeometrySurfaceV1{
                        nullptr, nullptr, dsv, pipeline.DSVFormat, width, height, pipeline.SampleDesc};
                }
                std::copy_n(clear, 4, batch.script.clearColor);
                batch.script.clearDepth = 1.f;
            }
            const auto* shadow = projected ? &*projected : nullptr;
            const auto originalScriptDepth = batch.script.depth;
            auto sceneDepth = redirected ? sceneTargets.depth : mainDepth;
            if (!sceneDepth.resource) {
                sceneDepth.resource = sampleIndex ? f.resolvedDepth.Get() : f.depth.Get();
                sceneDepth.heap = dsvs.Get();
            }
            MmsDx12GeometrySurfaceV1 shadowDepth{};
            const ScenePipeline* groundPipeline = nullptr;
            if (shadow) {
                auto desc = redirected ? SceneGeometryPipeline(1, sceneTargets).desc : drawPipelines[pipelineIndex * 12 + 1];
                if ((mainStencil || !mms::dx12::GetDepthFormats(sceneDepth.format).hasStencil) &&
                    !(sceneDepth.resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) {
                    shadowDepth = StencilDepth(f.projectedDepth, sceneDepth);
                    desc.DSVFormat = shadowDepth.format;
                }
                groundPipeline = &GroundShadowPipeline(desc, shadow->blend, redirected);
            }
            const auto restoreTargets = [&](const MmsDx12GeometrySurfaceV1& depth) {
                if (redirected) {
                    auto targets = sceneTargets;
                    targets.depth = depth;
                    BindSceneTargetViews(f.list.Get(), targets);
                } else {
                    const D3D12_CPU_DESCRIPTOR_HANDLE colors[]{rtv, motionRtv, outlineRtv};
                    f.list->OMSetRenderTargets(aaEnabled ? 3 : 1, colors, FALSE, &depth.view);
                    SetScriptViewport(f.list.Get(), width, height);
                }
                stockViewport = false;
                bindGeometry();
            };
            const int accessorySplit = app->AccessoryRenderSplitOrder();
            for (const auto phase : drawPhases) {
                if (!shadow && phase < DrawPhase::Opaque) continue;
                if (shadowDepth.resource && phase == DrawPhase::ProjectedAccessory) {
                    CopyProjectedDepth(f.list.Get(), slot * 2, sceneDepth, shadowDepth);
                    f.list->ClearDepthStencilView(shadowDepth.view, D3D12_CLEAR_FLAG_STENCIL, 1.f, 0, 0, nullptr);
                    batch.script.depth = shadowDepth;
                    restoreTargets(shadowDepth);
                } else if (shadowDepth.resource && phase == DrawPhase::Opaque) {
                    CopyProjectedDepth(f.list.Get(), slot * 2 + 1, shadowDepth, sceneDepth);
                    batch.script.depth = originalScriptDepth;
                    restoreTargets(sceneDepth);
                }
                const bool shadowAccessories = phase == DrawPhase::ProjectedAccessory;
                const size_t count = shadowAccessories ? shadow->accessoryDraws.size() : draws.size();
                for (size_t ordinal = 0; ordinal < count; ++ordinal) {
                    const size_t i = shadowAccessories ? shadow->accessoryDraws[ordinal] : ordinal;
                    const auto& draw = draws[i];
                    const bool ground = ProjectedPhase(phase);
                    const bool edge = phase == DrawPhase::Edge;
                    const bool transparent = !ground && !edge && draw.alpha;
                    if (!EligibleDraw(draw, phase, shadow, accessorySplit) || (!ground && draw.materialAmbient[3] <= 0))
                        continue;
                    unsigned pso = GeometryPipelineIndex(draw, edge, app->antialiasing.outlineHull);
                    if (app->WireframeRenderingEnabled()) pso += 6;
                    const unsigned index = pipelineIndex * 12 + pso;
                    const auto* scenePipeline = ground ? groundPipeline :
                        redirected ? &SceneGeometryPipeline(pso, sceneTargets) :
                        mainStencil ? &MainStencilPipeline(index, mainDepth) : nullptr;
                    const auto& desc = scenePipeline ? scenePipeline->desc : drawPipelines[index];
                    auto* fallback = scenePipeline ? scenePipeline->pso.Get() : drawPso[index].Get();
                    ComPtr<ID3D12PipelineState> replacement;
                    const bool captureThisDraw = captureMesh && !ground && !edge && !draw.carrierOnly &&
                        MeshCaptureWantsDraw(*app, draw);
                    if (captureThisDraw) meshCaptureFrame.eligibleDraws.push_back(i);
                    if (selectMaterial && !draw.capturedEffectGeometry) {
                        const auto mode = ground ? MMS_DX12_GEOMETRY_SHADOW : edge ? MMS_DX12_GEOMETRY_EDGE :
                            BodyEffectMode(draw, selfShadow);
                        const uint32_t flags = (transparent ? MMS_DX12_MATERIAL_TRANSPARENT_PASS : 0u) |
                            (redirected ? MMS_DX12_MATERIAL_SCENE_TARGETS : 0u);
                        if (captureThisDraw) {
                            auto captureDesc = desc;
                            captureDesc.StreamOutput = kMeshCaptureSoDesc;
                            replacement = SelectMaterial(*app, batch, draw, captureDesc, mode, flags, nullptr);
                            if (!batch.ready && !replacement) {
                                GeometryBatch probe{Device(), anisoPointMipSupported};
                                probe.script = batch.script;
                                probe.uploadOwner = this;
                                probe.uploadFrame = &f;
                                auto probeReplacement = SelectMaterial(*app, probe, draw, desc, mode, flags, nullptr);
                                if (probe.ready || probeReplacement)
                                    throw std::runtime_error("The active DX12 material plugin rejected stream-output mesh readback");
                                meshCaptureFrame.stockDraws.push_back(i);
                            }
                        } else {
                            replacement = SelectMaterial(*app, batch, draw, desc, mode, flags, ground ? shadow : nullptr);
                        }
                    } else if (captureThisDraw) {
                        meshCaptureFrame.stockDraws.push_back(i);
                    }
                    const auto hostConstants = ground ? f.projectedConstants->GetGPUVirtualAddress() +
                        shadow->constantsByDraw[i] * constantStride : f.constants->GetGPUVirtualAddress() +
                        (i * 2 + unsigned(edge)) * constantStride;
                    BindDrawTextures(f.list.Get(), draw, slot, ground);
                    if (ground) f.list->OMSetStencilRef(desc.DepthStencilState.StencilEnable ? 2 : 0);
                    // Stock MMD geometry uses the DX9 integer pixel center. Plugins
                    // select their own convention for each submitted pass.
                    setStockViewport(!batch.ready && !replacement);
                    DrawMaterialGeometry(f, slot, f.list.Get(), draw, batch, hostConstants, std::move(replacement), fallback,
                        captureThisDraw ? i : SIZE_MAX);
                    if (ground) f.list->OMSetStencilRef(0);
                }
                if (phase == DrawPhase::Opaque && app->GroundGridEnabled()) {
                    drawGroundGrid();
                    bindGeometry();
                }
            }
        }
        setStockViewport(false);
        if (sceneTransitions) {
            for (unsigned i = 0; i < sceneTransitions; ++i)
                std::swap(sceneBarriers[i].Transition.StateBefore, sceneBarriers[i].Transition.StateAfter);
            f.list->ResourceBarrier(sceneTransitions, sceneBarriers.data());
        }
        if(aaEnabled) {
            D3D12_RESOURCE_BARRIER aaTargets[]={
                Barrier(aa.motion.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                Barrier(aa.outlineMask.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
            f.list->ResourceBarrier(2,aaTargets);
            if(geometry) {
                aa.vertexTicket=ticket;aa.vertexCount=ticket.count;aa.camera=motionWvp;aa.view=wv;
            }else {aa.vertexTicket={};aa.vertexCount=0;}
        }
        if (sampleIndex && !redirected) {
            const bool srgb = resolvedDisplayColor != nullptr;
            D3D12_RESOURCE_BARRIER resolve[]={Barrier(f.multisampleColor.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,srgb?D3D12_RESOURCE_STATE_COPY_DEST:D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            f.list->ResourceBarrier(2,resolve);
            f.list->ResolveSubresource(srgb?resolvedDisplayColor.Get():f.color.Get(),0,f.multisampleColor.Get(),0,
                srgb?DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:DXGI_FORMAT_B8G8R8A8_UNORM);
            if (srgb) {
                // Keep the public scene color typed UNORM for existing viewport consumers.
                auto copy=Barrier(resolvedDisplayColor.Get(),D3D12_RESOURCE_STATE_RESOLVE_DEST,D3D12_RESOURCE_STATE_COPY_SOURCE);
                f.list->ResourceBarrier(1,&copy);
                f.list->CopyResource(f.color.Get(),resolvedDisplayColor.Get());
                std::swap(copy.Transition.StateBefore,copy.Transition.StateAfter);
                f.list->ResourceBarrier(1,&copy);
            }
            for(auto& transition:resolve)std::swap(transition.Transition.StateBefore,transition.Transition.StateAfter);
            f.list->ResourceBarrier(2,resolve);
            rtv.ptr-=3*rtvStep;
        }
        auto& lists = f.submission;
        lists.clear();
        lists.reserve(6);
        if (layerListRecorded) lists.push_back(f.layerList.Get());
        lists.push_back(f.list.Get());
        auto* present = f.list.Get();
        viewportNeedsFrame = false;
        if (viewportPass) {
            for (const auto& object : viewportObjects) {
                if (object.kind != MMS_DX12_OBJECT_ACCESSORY) continue;
                auto& cache = mmeObjectModulation[kModelSlotCount + object.slot];
                if (cache.sceneColorFrame == renderSerial && cache.lateAccessoryShader)
                    cache.sceneModulation.retained = mmeShaderModulation;
            }
            auto* pluginDepth = redirected && sampleIndex ? f.resolvedDepth.Get() : ResolvePluginDepth(f.list.Get(), f, slot, mainDepth);
            Check12(f.list->Close(), "native scene close");
            captureCleanup.openList = nullptr;
            OpenList(f, f.effectList);
            captureCleanup.openList = f.effectList.Get();
            MmsDx12ViewportFrameV1 frame{};
            DescribeViewportSnapshot(frame, *app, f, slot, world, view, projection, wvp, sampleInfo, f.effectList.Get());
            frame.commands = f.effectList.Get(); frame.depth = pluginDepth; frame.colorRtv = rtv;
            if (geometry) SetViewportGeometry(frame, f, ticket);
            std::memcpy(frame.unjitteredWorldViewProjection, &motionWvp, sizeof(motionWvp));
            if (!sampleInfo) {
                frame.sceneRevision = ViewportSceneRevision(frame, app->CurrentFrame(), sorting,
                                                            app->PlaybackActive() || captureEnabled, accessoryState);
            }
            uint32_t requestNextFrame = 0;
            frame.requestNextFrame = &requestNextFrame;
            OffscreenReplay replay{*this, *app, f, frame.vertices, slot, &frame, &motionWvp, &wv, selfShadow,
                projected ? &*projected : nullptr};
            frame.offscreen = &replay;
            frame.recordOffscreen = RecordOffscreen;
            pluginUsed = true;
            const MmsSpan styles{viewportMaterialStyles.data(), viewportMaterialStyles.size(),
                sizeof(MmsDx12ViewportMaterialStyleV1), 1};
            const MmsSpan materialShadows{viewportMaterialShadows.data(), viewportMaterialShadows.size(),
                sizeof(MmsDx12ViewportMaterialShadowV1), 1};
            auto outputs = sceneTargets;
            outputs.h = {sizeof(outputs), 1, 0};
            if (!outputs.colorCount) outputs.colorCount = 1;
            if (!outputs.colors[0].resource) {
                outputs.colors[0] = sceneSelection.baseColor;
                outputs.colors[0].resource = frame.color;
                outputs.colors[0].heap = rtvs.Get();
            }
            if (!outputs.depth.resource) {
                outputs.depth = sceneSelection.baseDepth;
                outputs.depth.resource = frame.depth;
                outputs.depth.heap = dsvs.Get();
            }
            const auto& images = sceneSelection.postprocessImages;
            const MmsSpan postprocessImages{images.data(), images.size(), sizeof(MmsDx12PostprocessImageV1), 1};
            const auto result = plugins::RecordDx12ViewportPass(frame, effectClocks, styles, materialShadows,
                outputs, postprocessImages, sampleInfo);
            Check12(Device()->GetDeviceRemovedReason(), "native viewport device removed during callback");
            const auto closed = f.effectList->Close();
            captureCleanup.openList = nullptr;
            const bool postprocessed = result == MMS_OK && SUCCEEDED(closed);
            if (video && requestNextFrame > 1)
                throw std::runtime_error("DX12 video viewport callback returned an invalid sample request");
            if (postprocessed) {
                viewportRecorded = true;
                lists.push_back(f.effectList.Get());
                viewportNeedsFrame = requestNextFrame != 0 && (video ||
                    (frame.sceneRevision != 0 && viewportScene.consecutivePoseChanges < 2));
            } else {
                viewportScene.valid = false;
                if (video) throw std::runtime_error("DX12 video viewport callback failed: " +
                                                    std::to_string(result == MMS_OK ? MMS_E_FAILED : result));
            }
            if (FAILED(closed)) {
                runtime_log::Write("DX12 viewport pass discarded: command list close hr=0x%08lX", closed);
                f.effectList.Reset();
            }
            OpenList(f, f.presentList);
            present = f.presentList.Get();
            captureCleanup.openList = present;
            lists.push_back(present);
            if (!postprocessed && sceneTargets.colors[0].resource)
                PresentSceneColor(present, slot, sceneTargets.colors[0], viewportRtv);
        } else {
            viewportScene.valid = false;
        }
        AaFinish(present, slot, redirected);
        if (layerRequestNextFrame != 0 && (video || viewportScene.consecutivePoseChanges < 2))
            viewportNeedsFrame = true;
        CompositeNamedLayers(present, f, slot, viewportRtv,
            (redirected && sceneTargets.depth.resource) ? sceneTargets.depth : mainDepth);
        if (accessoryUsesScreen) CaptureAccessoryScreen(present, f.color.Get());
        const bool finished = !viewportNeedsFrame;
        if ((video ? finished : bool(swap)) && plugins::HasDx12Postprocess(video ? video->mode : 0)) {
            const MmsDx12GeometrySurfaceV1& postDepthSource =
                (redirected && sceneTargets.depth.resource) ? sceneTargets.depth : mainDepth;
            ID3D12Resource* postDepth = (!redirected && f.resolvedDepth && f.resolvedDepthSerial == f.renderSerial)
                ? f.resolvedDepth.Get()
                : ResolvePluginDepth(present, f, slot, postDepthSource);
            Check12(present->Close(), "native postprocess input close");
            captureCleanup.openList = nullptr;
            MmsDx12PostprocessFrameV1 post{};
            post.deviceGeneration = generation;
            post.frameSerial = f.renderSerial;
            post.width = width;
            post.height = height;
            post.colorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
            post.device = Device();
            post.color = f.color.Get();
            post.colorRtv = viewportRtv;
            post.lifetime = &f;
            post.retain = Frame::Retain;
            if (video) {
                post.exportMode = video->mode;
                post.sampleCount = video->sampleIndex + 1;
                post.outputFrame = video->outputFrame;
                post.timelineFrame = video->timelineFrame;
                post.timelineSeconds = video->timelineSeconds;
            }
            post.depth = postDepth;
            // MMD keeps camera pivot/orbit/attachment in D3DTS_WORLD and only
            // the fixed +Z dolly in D3DTS_VIEW; overlays need world-to-view (wv).
            std::memcpy(post.view, &wv, sizeof(post.view));
            std::memcpy(post.projection, &projection, sizeof(post.projection));
            frameDataContexts[slot] = {this, app, slot, nullptr,
                geometry ? skin.OutputResource(ticket) : nullptr, geometry ? ticket.count : 0u};
            post.frameDataContext = &frameDataContexts[slot];
            post.queryData = [](void* ctx, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
                if (!ctx || !dataId.data || !dataId.bytes || dataId.bytes >= 256u) return MMS_E_ARGUMENT;
                char idBuf[256];
                std::memcpy(idBuf, dataId.data, static_cast<size_t>(dataId.bytes));
                idBuf[dataId.bytes] = '\0';
                return QueryFrameData(ctx, idBuf, outStruct, outSize);
            };
            PostprocessRecording recording{*this, f, viewportRtv, slot};
            const auto recorded = plugins::RecordDx12Postprocess(post,
                {&recording, PostprocessRecording::Begin, PostprocessRecording::Finish});
            Check12(Device()->GetDeviceRemovedReason(), "native device removed during postprocess");
            if (video && recorded != MMS_OK)
                throw std::runtime_error("DX12 export postprocess failed: " + std::to_string(recorded));
            OpenList(f, f.postprocessTail);
            present = f.postprocessTail.Get();
            captureCleanup.openList = present;
            lists.push_back(present);
        }
        const bool timingCapture = timed && !video && !TimingCaptureDirectory().empty();
        if (!video) DrawHud(app,present,f,slot,timingCapture && TimingCaptureDisplayEnabled());
        if (timingCapture) present->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + 3);
        if(captureEnabled || (video && finished) || timingCapture){
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT rows;UINT64 rowBytes,total;
            auto desc=f.color->GetDesc();Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,&rows,&rowBytes,&total);
            Buffer(f.capture,total,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);present->ResourceBarrier(1,&b);
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=f.color.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=f.capture.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=footprint;
            present->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
        }else b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT);
        present->ResourceBarrier(1,&b);
        if (timed) {
            if (!timingCapture) present->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + 3);
            const UINT offset = geometry ? 0 : 2;
            present->ResolveQueryData(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + offset,
                4 - offset, f.timestamps.Get(), offset * sizeof(UINT64));
        }
        if (captureMesh) RecordMeshCaptureCopies(present, geometry, ticket);
        Check12(present->Close(),"native close");
        captureCleanup.openList = nullptr;
        if (f.assetListOpen) {
            Check12(f.assetList->Close(), "native FX asset uploads close");
            f.assetListOpen = false;
            lists.insert(lists.begin(), f.assetList.Get());
        }
        if (timed) {
            OpenList(f, f.timestampList);
            f.timestampList->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + 2);
            Check12(f.timestampList->Close(), "native GPU timing marker close");
            lists.insert(lists.begin(), f.timestampList.Get());
        }
        if (f.scriptRecordingError) std::rethrow_exception(f.scriptRecordingError);
        skin.Queue()->ExecuteCommandLists(static_cast<UINT>(lists.size()), lists.data());
        readback.Executed(lists.data(), lists.size());
        bool retained = !geometry || skin.RetainForQueuedGraphics(ticket);
        if (retained && motionValid && previous.vertexTicket.slot != ticket.slot)
            retained = skin.RetainForQueuedGraphics(previous.vertexTicket);
        // The preview admission fence also covers the skinning slot's reuse
        // signal. Its next Submit can then reuse a slot without a CPU wait.
        const auto signal = skin.Queue()->Signal(fence.Get(), ++sequence);
        readback.Signaled(fence.Get(), sequence, signal);
        Check12(signal,"native signal");f.done=sequence;
        if (timed) {
            f.timingPending = true;
            f.timedFrame = app->CurrentFrame();
            f.timedSkin = geometry;
            f.timedWidth = width;
            f.timedHeight = height;
        }
        if(!retained)throw std::runtime_error(skin.Error());
        if (captureMesh) {
            Wait(f.done);
            FinalizeMeshCapture(geometry, ticket, motionWvp);
        }
        lastSlot=slot;
        lastTicket=ticket;
        lastSorted=sorting;
        lastDepth={wv._13,wv._23,wv._33,wv._43};
        if (swap) {
            const bool hidden = !(GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) ||
                !(GetWindowLongPtrW(presentationWindow, GWL_STYLE) & WS_VISIBLE);
            if (hidden) {
                // Keep the previous viewport visible during asynchronous preparation.
                Wait(f.done);
                constexpr UINT show = SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW;
                if (!SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, show) ||
                    !SetWindowPos(presentationWindow, window, 0, 0, 0, 0, show))
                    throw std::runtime_error("native viewport reveal");
            }
            const UINT flags = nonblocking && !hidden ? DXGI_PRESENT_DO_NOT_WAIT : 0;
            const auto hr = swap->Present(0, flags);
            if (flags && hr == DXGI_ERROR_WAS_STILL_DRAWING) return false;
            Check12(hr, "native present");
            if (viewportRecorded) historySubmission = {app, app->SceneGeneration(), f.done};
            if (!viewportPresented) {
                viewportPresented = true;
                runtime_log::Trace("DX12 viewport presented first frame");
            }
            return true;
        }
        return finished;
    }
    void ReadVideo(void* output, size_t length, size_t topDownPitch) {
        auto& frame = frames[lastSlot];
        const size_t rowBytes = size_t(width) * 4;
        const size_t stride = topDownPitch ? topDownPitch : rowBytes;
        if (!output || !frame.capture || !rowBytes || stride < rowBytes || length % stride || length / stride != height)
            throw std::runtime_error("native video readback buffer size");
        Wait(frame.done);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 total = 0;
        const auto description = frame.color->GetDesc();
        Device()->GetCopyableFootprints(&description, 0, 1, 0, &footprint, nullptr, nullptr, &total);
        void* pixels = nullptr;
        D3D12_RANGE range{0, size_t(total)};
        Check12(frame.capture->Map(0, &range, &pixels), "native video map");
        auto* dst = static_cast<unsigned char*>(output);
        const auto* src = static_cast<const unsigned char*>(pixels) + footprint.Offset;
        for (unsigned row = 0; row < height; ++row) {
            const unsigned destinationRow = topDownPitch ? row : height - row - 1;
            std::memcpy(dst + size_t(destinationRow) * stride,
                        src + size_t(row) * footprint.Footprint.RowPitch, rowBytes);
        }
        const D3D12_RANGE written{0,0};
        frame.capture->Unmap(0, &written);
        Check12(Device()->GetDeviceRemovedReason(), "native export device removed before publication");
    }
    void Validate(const wchar_t* path) {
        WaitAll();auto& f=frames[lastSlot];
        std::vector<gpu::Output> skinned;
        if (lastSorted && lastTicket.fence && !skin.Readback(lastTicket,skinned))
            throw std::runtime_error(skin.Error());
        Check12(f.allocator->Reset(),"validation allocator");Check12(f.list->Reset(f.allocator.Get(),nullptr),"validation list");
        ComPtr<ID3D12Resource> readIndices;
        if(!indices.empty()){
            Buffer(readIndices,indices.size()*4,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            auto b=Barrier(f.indices.Get(),kSceneIndices,D3D12_RESOURCE_STATE_COPY_SOURCE);f.list->ResourceBarrier(1,&b);
            f.list->CopyBufferRegion(readIndices.Get(),0,f.indices.Get(),0,indices.size()*4);
            b=Barrier(f.indices.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,kSceneIndices);f.list->ResourceBarrier(1,&b);
        }
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT rows;UINT64 rowBytes,total;
        auto desc=f.color->GetDesc();Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,&rows,&rowBytes,&total);
        Check12(f.list->Close(),"validation close");ID3D12CommandList* lists[]={f.list.Get()};skin.Queue()->ExecuteCommandLists(1,lists);
        Check12(skin.Queue()->Signal(fence.Get(),++sequence),"validation signal");f.done=sequence;WaitAll();
        if(readIndices){
            void* mapped;D3D12_RANGE range{0,indices.size()*4};Check12(readIndices->Map(0,&range,&mapped),"validation index map");
            std::vector<unsigned> actual(indices.size());memcpy(actual.data(),mapped,indices.size()*4);readIndices->Unmap(0,nullptr);
            for (const auto& draw:draws) {
                std::vector<unsigned> order(draw.count/3);
                std::iota(order.begin(),order.end(),0);
                if (lastSorted && draw.alpha) {
                    std::vector<float> depths(order.size());
                    for (unsigned i=0;i<order.size();++i) for (unsigned n=0;n<3;++n) {
                        const auto& p=skinned[indices[draw.first+3*i+n]].position;
                        depths[i]+=(p[0]*lastDepth[0]+p[1]*lastDepth[1]+p[2]*lastDepth[2]+lastDepth[3])*(1.f/3.f);
                    }
                    std::stable_sort(order.begin(),order.end(),[&](unsigned a,unsigned b){return depths[a]>depths[b];});
                }
                for (unsigned i=0;i<order.size();++i) for (unsigned n=0;n<3;++n)
                    if (actual[draw.first+3*i+n]!=indices[draw.first+3*order[i]+n])
                        throw std::runtime_error("GPU transparent index order mismatch");
            }
        }
        if(path){
            if(!f.capture)throw std::runtime_error("capture requires validation mode");
            FILE* file=nullptr;if(_wfopen_s(&file,path,L"wb")||!file)throw std::runtime_error("capture file open");
            BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(BITMAPINFOHEADER);header.bfSize=header.bfOffBits+width*height*4;
            BITMAPINFOHEADER info{};info.biSize=sizeof info;info.biWidth=width;info.biHeight=-LONG(height);info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
            void* mapped;D3D12_RANGE range{0,size_t(total)};HRESULT hr=f.capture->Map(0,&range,&mapped);
            if(FAILED(hr)){fclose(file);Check12(hr,"capture map");}
            bool ok=fwrite(&header,sizeof header,1,file)==1&&fwrite(&info,sizeof info,1,file)==1;
            for(unsigned y=0;y<height;++y)ok=(fwrite(static_cast<char*>(mapped)+footprint.Offset+y*footprint.Footprint.RowPitch,width*4,1,file)==1)&&ok;
            f.capture->Unmap(0,nullptr);fclose(file);if(!ok)throw std::runtime_error("capture write");
            ValidateHud(path,f);
        }
        ComPtr<ID3D12InfoQueue> info;
        if(SUCCEEDED(Device()->QueryInterface(IID_PPV_ARGS(&info))))
            for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);
                auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());Check12(info->GetMessage(i,message,&size),"debug message");
                if(message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(message->pDescription);}
    }
};
bool enabled=false;
bool validationEnabled=false;
bool previewRecoveryPending = false;
std::unique_ptr<Native> native;
// The editor window never paints the presentation rectangle with GDI
// (HandleWindowPaint excludes it), so the D3D12 preview's child windows hold
// the only image there. A scene mutation that tears the preview down exposes
// the unpainted window background (black) until a replacement preview has
// created its device and presented again. Remember that one legacy frame still
// has to be presented so the next eligible frame can draw the D3D9 scene before
// the preview is rebuilt.
bool previewFallbackFrame = false;
// A scene mutation runs as one synchronous command with rendering suppressed.
// Destroying the preview there would leave the presentation rectangle black for
// the whole command; defer the teardown to the next interactive render, which
// follows it with a legacy frame.
bool previewTeardownDeferred = false;
void ReleaseNativeRenderer() {
    previewTeardownDeferred = false;
    if (native && native->viewportPresented) previewFallbackFrame = true;
    native.reset();
}
std::string status="disabled";
struct VideoSession {
    MMDApp* app = nullptr;
    HWND window = nullptr;
    uint64_t start = 0, scene = 0, revision = 0;
    uint32_t frame = UINT32_MAX, samples = 0, mode = 0;
    int timelineFrame = 0;
    double timelineSeconds = 0;
    bool ready = false;
    std::unique_ptr<Native> renderer;
    bool Matches(MMDApp* candidate) const noexcept {
        return candidate && app == candidate && window == candidate->RecordingWindow() &&
            start == candidate->RecordingStartGeneration();
    }
} videoSession;

bool MmeAllowsNativeViewport(MMDApp* app, uint32_t exportMode = 0) {
    // MME owns the legacy viewport while its effects are enabled, including
    // on D3D9On12. A requested native pass can take over when effects are off.
    return !LegacyMmeLoaded() || ((plugins::HasDx12ViewportPass() || plugins::HasDx12Postprocess(exportMode)) &&
        LegacyMmeEffectsDisabled(app));
}

bool NativeVideoSceneSupported(MMDApp* app, uint32_t mode) {
    return enabled && !plugins::Dx9ViewportFallbackActive() && MmeAllowsNativeViewport(app, mode) && !app->AviStereoOutput() &&
        !mmv4mms::Active() && !app->AviBackgroundEnabled() &&
        !app->PictureBackgroundEnabled() &&
        !NativeBakePreviewActive() && !deformed_mesh_capture::Active() &&
        !native_mesh::BakeCaptureActive() && mesh_bake_cache::SupportsNativeMeshReplay();
}

bool HasNativeExportPipeline(uint32_t mode) noexcept {
    return plugins::HasDx12VideoExportPass(mode) || plugins::HasDx12Postprocess(mode);
}

uint32_t CurrentVideoExportMode(MMDApp* app) {
    if (image_sequence::StillActive(app))
        return image_sequence::Transparent(app) ? MMS_DX12_VIDEO_EXPORT_STILL_ALPHA : MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE;
    if (image_sequence::Active(app))
        return image_sequence::Transparent(app) ? MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA :
            MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE;
    return TransparentExportActive(app) ? MMS_DX12_VIDEO_EXPORT_ALPHA : MMS_DX12_VIDEO_EXPORT_OPAQUE;
}

double ExportCursorSeconds(MMDApp* app, bool still) noexcept {
    return still ? double(app->CurrentFrame()) / playback_timing::kTimelineFps : app->PlaybackCursorSeconds();
}
}
void EnableD3D12Native(bool value, bool validation) {
    enabled = value;
    validationEnabled = validation;
    previewRecoveryPending = false;
    if (!value) ShutdownD3D12Native();
    status = value ? "requested" : "disabled";
}
void EnableD3D12Cpu(bool value) { cpuRequested = value; }
bool ValidateD3D12Native(const wchar_t* path){
    if(!native)return false;
    try{native->Validate(path);return true;}catch(const std::exception& e){status=e.what();return false;}
}
const char* D3D12NativeStatus(){
    return status.c_str();
}
bool WaitD3D12Native(){
    if(!native)return false;
    try{native->WaitAll();return true;}
    catch(const std::exception& e){status=e.what();return false;}
}
bool D3D12NativeAvailable(){
    // A saved DX9 preference still allows the user to switch back to DX12.
    return enabled;
}
void ShutdownD3D12Native(){
    // Scene mutations suppress frames until they finish, so the last presented
    // preview frame must stay visible through the mutation. The deferred
    // teardown runs on the next interactive render, before the replacement
    // legacy frame is drawn.
    if (native && g_Block && g_Block->SceneMutationInProgress()) {
        previewTeardownDeferred = true;
        return;
    }
    ReleaseNativeRenderer();
}
void SuspendD3D12Native(){
    // Temporary fallbacks (recording window, floating/fullscreen preview,
    // bake capture) must not destroy the preview device: rebuilding its
    // pipelines and textures after the export finishes re-renders the whole
    // scene. Hide the presentation children and keep every cache instead.
    if (native) native->SuspendPresentation();
}
void ForgetD3D12Model(){
    if (!native) return;
    // The deleted model's GPU buffers may still be referenced by submitted
    // frames; wait once, then let the next frame rebuild the identity-derived
    // textures and index cache while the device and pipelines stay alive.
    try { native->WaitAll(); } catch (...) {}
    native->aaSamples = 0;
    native->viewportScene.valid = false;
}
void QuiesceD3D12Postprocess() noexcept { if (native) native->QuiescePostprocess(); }
bool D3D12VideoExportActive(MMDApp* app) noexcept {
    return videoSession.mode != 0 && videoSession.Matches(app);
}
bool D3D12StillExportRequested(MMDApp* app) noexcept {
    if (!app || !app->RecordingWindow() || !image_sequence::StillActive(app)) return false;
    if (videoSession.Matches(app)) return videoSession.mode != 0;
    const auto mode = CurrentVideoExportMode(app);
    return NativeVideoSceneSupported(app, mode) && HasNativeExportPipeline(mode);
}
void FinishD3D12VideoExport(MMDApp* app) noexcept {
    if (videoSession.app == app) videoSession = {};
}
D3D12VideoSample RenderD3D12VideoSample(MMDApp* app, const float world[16]) {
    if (!app || !app->RecordingWindow()) return D3D12VideoSample::Inactive;
    const bool still = image_sequence::StillActive(app);
    if (!still && !app->FrameStepPlayback()) return D3D12VideoSample::Inactive;
    if (!videoSession.Matches(app)) {
        videoSession = {};
        videoSession.app = app;
        videoSession.window = app->RecordingWindow();
        videoSession.start = app->RecordingStartGeneration();
        videoSession.scene = app->SceneGeneration();
        const auto mode = CurrentVideoExportMode(app);
        if (HasNativeExportPipeline(mode) && NativeVideoSceneSupported(app, mode)) videoSession.mode = mode;
    }
    if (!videoSession.mode) return D3D12VideoSample::Inactive;
    try {
        if (!NativeVideoSceneSupported(app, videoSession.mode) || CurrentVideoExportMode(app) != videoSession.mode ||
            app->SceneGeneration() != videoSession.scene)
            throw std::runtime_error("DX12 video viewport is unavailable for the active scene or export settings");
        const int width = !still && app->AviOutputWidth() > 0 ? app->AviOutputWidth() : app->RenderWidth();
        const int height = !still && app->AviOutputHeight() > 0 ? app->AviOutputHeight() : app->RenderHeight();
        if (width <= 0 || height <= 0 || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || (!still && app->state.recordedFrameCount < 0))
            throw std::runtime_error("DX12 video dimensions or frame index invalid");
        if (!videoSession.renderer) {
            auto renderer = std::make_unique<Native>();
            renderer->videoViewportPass = plugins::HasDx12VideoExportPass(videoSession.mode);
            // The renderer has its own generation and queue. D3D12 may return
            // the same device for the adapter, which must be verified for each export.
            renderer->Initialize(nullptr, false);
            uint64_t previewGeneration = 0;
            if (still && renderer->videoViewportPass && native &&
                native->historySubmission.Ready(app, app->SceneGeneration(), native->Device(),
                    renderer->Device(), native->fence.Get(), native->event, 10000))
                previewGeneration = native->generation;
            if (plugins::BeginDx12VideoExport(renderer->generation, videoSession.mode, previewGeneration) != MMS_OK)
                throw std::runtime_error("DX12 video viewport recorder is unavailable");
            renderer->videoExportLease = true;
            if (still) runtime_log::Trace("DX12 still export generation=%llu scene=%llu previewHistoryGeneration=%llu",
                static_cast<unsigned long long>(renderer->generation), static_cast<unsigned long long>(videoSession.scene),
                static_cast<unsigned long long>(previewGeneration));
            videoSession.renderer = std::move(renderer);
        }
        const auto frame = still ? 0u : uint32_t(app->state.recordedFrameCount);
        const double seconds = ExportCursorSeconds(app, still);
        const double timeline = still ? double(app->CurrentFrame()) : std::floor(playback_timing::TimelineFrame(seconds));
        if (!std::isfinite(timeline) || timeline < INT32_MIN || timeline > INT32_MAX)
            throw std::runtime_error("DX12 video timeline position invalid");
        const int timelineFrame = int(timeline);
        if (videoSession.frame != frame) {
            videoSession.frame = frame;
            videoSession.samples = 0;
            videoSession.ready = false;
            videoSession.revision = app->SceneRevision();
            videoSession.timelineFrame = timelineFrame;
            videoSession.timelineSeconds = seconds;
        } else if (videoSession.revision != app->SceneRevision() || videoSession.timelineSeconds != seconds) {
            throw std::runtime_error("DX12 video scene changed while accumulating");
        }
        if (!videoSession.ready) {
            if (videoSession.samples >= MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES)
                throw std::runtime_error("DX12 video sample limit reached");
            const VideoSampleInput sample{unsigned(width), unsigned(height), frame, videoSession.samples++,
                                          videoSession.timelineFrame, videoSession.timelineSeconds, videoSession.mode};
            videoSession.ready = videoSession.renderer->Render(app, world, &sample);
            runtime_log::Trace("DX12 video sample output=%u sample=%u timeline=%d seconds=%.9f size=%dx%d ready=%u",
                frame, sample.sampleIndex, sample.timelineFrame, sample.timelineSeconds, width, height,
                unsigned(videoSession.ready));
        }
        return videoSession.ready ? D3D12VideoSample::Ready : D3D12VideoSample::Pending;
    } catch (const std::exception& error) {
        status = error.what();
        runtime_log::Write("DX12 video export failed: %s", status.c_str());
        return D3D12VideoSample::Failed;
    }
}
bool ReadD3D12VideoFrame(MMDApp* app, void* pixels, std::size_t bytes, std::size_t topDownPitch) noexcept {
    if (!D3D12VideoExportActive(app) || !videoSession.ready || !videoSession.renderer) return false;
    const bool still = image_sequence::StillActive(app);
    if (CurrentVideoExportMode(app) != videoSession.mode ||
        videoSession.scene != app->SceneGeneration() || videoSession.revision != app->SceneRevision() ||
        videoSession.timelineSeconds != ExportCursorSeconds(app, still) ||
        videoSession.frame != (still ? 0u : uint32_t(app->state.recordedFrameCount))) return false;
    try { videoSession.renderer->ReadVideo(pixels, bytes, topDownPitch); return true; }
    catch (const std::exception& error) {
        status = error.what();
        runtime_log::Write("DX12 video readback failed: %s", status.c_str());
        return false;
    }
}
bool D3D12NativeEligible(MMDApp* app) {
    if(!enabled || plugins::Dx9ViewportFallbackActive() || !app || !FrameViewportRenderable(app) ||
        !MmeAllowsNativeViewport(app) ||
        app->RecordingWindow() || app->FloatingWindow() || app->FullscreenMode() || mmv4mms::Active() ||
        TransparentExportActive(app) || NativeBakePreviewActive() || deformed_mesh_capture::Active() ||
        native_mesh::BakeCaptureActive() || !mesh_bake_cache::SupportsNativeMeshReplay())return false;
    return true;
}
bool D3D12NativeNeedsFrame() {
    return !native || (native->aaEnabled && Native::AaTemporalMode(native->aaAlgorithm) &&
        native->aaSamples<(native->aaAlgorithm==antialias::Algorithm::Taa?8u:2u));
}
bool D3D12ViewportPassNeedsFrame() {
    return native && native->viewportNeedsFrame &&
        (plugins::HasDx12ViewportPass() || plugins::HasDx12LayerProducers());
}
bool D3D12ViewportNeedsRetry() {
    return native && native->previewRetry;
}
bool D3D12PlaybackSampleHeld(MMDApp* app) {
    return native && native->pendingPlaybackSample.Matches(app) && D3D12NativeEligible(app);
}
void InvalidateD3D12MaterialPreview() noexcept {
    if (!native) return;
    native->aaSamples = 0;
    native->viewportScene.valid = false;
}
bool DeferBusyD3D12Viewport() {
    if (!native || native->captureEnabled || !native->sequence) return false;
    // UINT64_MAX signals device removal. Let the normal render/error path
    // retire the device instead of retrying forever.
    if (native->fence->GetCompletedValue() >= native->sequence) return false;
    native->previewRetry = true;
    return true;
}
D3D12ViewportResult RenderD3D12Viewport(MMDApp* app, const float world[16], bool interactive) {
    using Result = D3D12ViewportResult;
    if(!enabled || plugins::Dx9ViewportFallbackActive() || !FrameViewportRenderable(app))return Result::Unavailable;
    // A scene mutation defers the preview teardown until frames run again.
    // Complete it here, in the first frame after the mutation, so the legacy
    // fallback below fills the presentation rectangle in the same frame.
    if (previewTeardownDeferred) {
        previewTeardownDeferred = false;
        ReleaseNativeRenderer();
    }
    // A preview torn down by a scene mutation left no image in the editor
    // presentation rectangle. Present one legacy frame before paying for a
    // replacement device and its pipelines; the caller falls through to the
    // D3D9 editor path on Unavailable. Only an interactive editor frame takes
    // the grant: direct renderer callers (tests, bake/export hand-offs) ask for
    // the preview itself and must not silently receive a D3D9 frame.
    if (interactive && !native && previewFallbackFrame) {
        previewFallbackFrame = false;
        runtime_log::Trace("DX12 viewport fallback frame after preview teardown");
        return Result::Unavailable;
    }
    try {
        const auto fallback=[&](const char* reason) {
            ReleaseNativeRenderer();
            status=reason;
            return Result::Unavailable;
        };
        if(!MmeAllowsNativeViewport(app))return fallback("Legacy MME viewport active");
        if(app->RecordingWindow()||app->FloatingWindow()||app->FullscreenMode())
            return fallback("D3D9 fallback: recording/floating/fullscreen");
        // A parked preview (recording/floating/fullscreen or bake capture)
        // resumes on the same device and keeps its compiled pipelines.
        if (native) native->ResumePresentation();
        if(!native){native=std::make_unique<Native>();native->Initialize(app->MainWindow(),validationEnabled);}
        const bool nonblocking = interactive && !native->captureEnabled && !meshCapture.active;
        if (nonblocking && DeferBusyD3D12Viewport()) return Result::Deferred;
        native->previewRetry = !native->Render(app, world, nullptr, nonblocking);
        status = "D3D12 native active";
        if (!native->previewRetry) previewRecoveryPending = false;
        return native->previewRetry ? Result::Deferred : Result::Presented;
    } catch (const std::exception& error) {
        status = error.what();
        const bool removed = native && native->Device() && FAILED(native->Device()->GetDeviceRemovedReason());
        if (meshCapture.active && !removed) {
            meshCapture.error = error.what();
            meshCapture.ready = false;
            return Result::Presented;
        }
        const bool retry = removed && !previewRecoveryPending;
        runtime_log::Write("D3D12 native fallback: %s", status.c_str());
        runtime_log::Trace("D3D12 native viewport failed: %s", status.c_str());
        ReleaseNativeRenderer();
        previewRecoveryPending = retry;
        if (retry) {
            runtime_log::Trace("D3D12 native viewport recovery queued after device removal");
            updates::RequestViewport(app, false);
        } else enabled = false;
        return Result::Unavailable;
    }
}
bool RenderD3D12Native(MMDApp* app, const float world[16]) {
    HostMmeEffectClock().BeginFrame();
    return RenderD3D12Viewport(app, world, false) == D3D12ViewportResult::Presented;
}
void BeginD3D12MeshCapture(bool selectedOnly) {
    meshCapture = {};
    meshCapture.active = true;
    meshCapture.selectedOnly = selectedOnly;
}
void BeginD3D12MeshCaptureFrame() {
    meshCapture.ready = false;
    meshCapture.error.clear();
    meshCapture.nativeMeshes.clear();
    meshCapture.renderedMeshes.clear();
}
bool ReadD3D12MeshCapture(std::vector<deformed_mesh_capture::Mesh>& nativeMeshes,
                          std::vector<deformed_mesh_capture::Mesh>& renderedMeshes,
                          std::string& error) {
    if (!meshCapture.active) {
        error = "DX12 mesh capture is inactive";
        return false;
    }
    if (!meshCapture.error.empty()) {
        error = meshCapture.error;
        return false;
    }
    if (!meshCapture.ready) {
        error = "DX12 mesh capture did not produce a frame";
        return false;
    }
    nativeMeshes = std::move(meshCapture.nativeMeshes);
    renderedMeshes = std::move(meshCapture.renderedMeshes);
    meshCapture.ready = false;
    error.clear();
    return true;
}
void EndD3D12MeshCapture() noexcept {
    meshCapture = {};
}
bool D3D12MeshCaptureActive() noexcept {
    return meshCapture.active;
}
}
#else
namespace mikumikustudio {
void EnableD3D12Cpu(bool) {}
namespace {
const char* status = "DX12 features are disabled in this build";
}
void EnableD3D12Native(bool enabled,bool) {
    status=enabled?"DX12 features are disabled in this build":"disabled";
}
bool RenderD3D12Native(MMDApp*,const float[16]) {return false;}
D3D12ViewportResult RenderD3D12Viewport(MMDApp*, const float[16], bool) { return D3D12ViewportResult::Unavailable; }
bool DeferBusyD3D12Viewport() { return false; }
bool D3D12ViewportNeedsRetry() { return false; }
bool D3D12PlaybackSampleHeld(MMDApp*) { return false; }
bool D3D12NativeEligible(MMDApp*) {return false;}
bool D3D12NativeNeedsFrame() {return false;}
bool D3D12ViewportPassNeedsFrame() {return false;}
D3D12VideoSample RenderD3D12VideoSample(MMDApp*, const float[16]) {return D3D12VideoSample::Inactive;}
bool D3D12VideoExportActive(MMDApp*) noexcept {return false;}
bool D3D12StillExportRequested(MMDApp*) noexcept {return false;}
bool ReadD3D12VideoFrame(MMDApp*, void*, std::size_t, std::size_t) noexcept {return false;}
void FinishD3D12VideoExport(MMDApp*) noexcept {}
void InvalidateD3D12MaterialPreview() noexcept {}
void ShutdownD3D12Native() {}
void SuspendD3D12Native() {}
void ForgetD3D12Model() {}
bool D3D12NativeAvailable() { return false; }
void QuiesceD3D12Postprocess() noexcept {}
bool ValidateD3D12Native(const wchar_t*) {return false;}
void BeginD3D12MeshCapture(bool) {}
void BeginD3D12MeshCaptureFrame() {}
bool ReadD3D12MeshCapture(std::vector<deformed_mesh_capture::Mesh>&,
                          std::vector<deformed_mesh_capture::Mesh>&,
                          std::string& error) {
    error = status;
    return false;
}
void EndD3D12MeshCapture() noexcept {}
bool D3D12MeshCaptureActive() noexcept { return false; }
const char* D3D12NativeStatus() {return status;}
bool WaitD3D12Native() {return false;}
}
#endif
