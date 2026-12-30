#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/d3d12_views.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/viewport_render_scale.hpp"
#if defined(MMD_ENABLE_DX12) && MMD_ENABLE_DX12
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mme_material_colors.hpp"
#include "sampler_state_snapshot.hpp"
#include "classic_msaa_resolve.hpp"
#include "classic_texture_mips.hpp"
#include "scene_font_revision.hpp"
#include "bg_overlay.hpp"
#include "classic_depth_transfer.hpp"
#include "playback_frame_audit.hpp"
#include "playback_fence_wake.hpp"
#include "dx12_render_submit_worker.hpp"
#include "d3d12_recording_preview.hpp"
#include "video_readback_queue.hpp"
#include "../plugins/dx12_readback_host.hpp"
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
#include "mikumikustudio/physics_scale.hpp"
#include "btBulletDynamicsCommon.h"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/model_alpha_pass.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <mms/dx12_deformer.h>
#include "mikumikustudio/mmv4mms.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/native_media.hpp"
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
#include "smaa_tables.hpp"
#include "d3d12_native_shaders.hpp"
#include "mme_effect_clock.hpp"
#include "d3d12_export_history.hpp"
#include "mikumikustudio/skinning_backend.hpp"
#include "ground_geometry.hpp"
#include "d3d12_viewport_bones.hpp"
#include "d3d12_viewport_indices.hpp"
#include "d3d12_index_history.hpp"
#include "d3d12_transparent_order.hpp"
#include "d3d12_shadow_bounds_history.hpp"
#include "outline_occlusion.hpp"
#include "d3d12_vertex_history.hpp"
#include "d3d12_viewport_vertices.hpp"
#include "d3d12_viewport_playback.hpp"
#include "viewport_geometry_frame.hpp"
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

struct ViewLease final : D3D12SceneLease {
    ComPtr<ID3D12Resource> color, pixels;
    ComPtr<ID3D12Fence> fence;
    UINT64 completion = 0;
    UINT pitch = 0;

    ID3D12Resource* ReadyColor(std::uint64_t current) const noexcept override {
        if (current != deviceGeneration || !completion) return nullptr;
        const auto completed = fence->GetCompletedValue();
        return completed >= completion && completed != UINT64_MAX ? color.Get() : nullptr;
    }
    bool CopyBgra(std::vector<std::uint8_t>& bytes) const override {
        if (!pixels || !ReadyColor(deviceGeneration)) return false;
        const size_t row = size_t(width) * 4;
        const D3D12_RANGE read{0, size_t(pitch) * (height - 1) + row}, empty{};
        std::vector<std::uint8_t> copy(row * height);
        void* data = nullptr;
        if (FAILED(pixels->Map(0, &read, &data))) return false;
        for (size_t y = 0; y < height; ++y)
            std::memcpy(copy.data() + y * row, static_cast<const std::uint8_t*>(data) + y * pitch, row);
        pixels->Unmap(0, &empty);
        bytes.swap(copy);
        return true;
    }
};

struct SceneViews {
    std::vector<D3D12SceneView> cameras;
    D3D12SceneConsumer record;
    void* user;
    bool accepted = false;
    bool admitted = true;
    bool lease = false, readback = false;
    decltype(D3D12SceneCapture::presentFailureForTesting) presentFailureForTesting = nullptr;
    void* presentTestContext = nullptr;
    bool unsupportedSamples = false;
    int accessorySplit = 0;
    unsigned shadowSize = 0;
    float shadowDensity = 0;
    std::array<float, 16> nativeShadow{};
    std::vector<std::shared_ptr<ViewLease>> pending;
};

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
                vertex.type = (vertex.type & ~0x200u) | 0x100u;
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

struct DeformerFailure final : std::runtime_error {
    explicit DeformerFailure(int32_t result)
        : std::runtime_error("DX12 post-skin deformer failed: " + std::to_string(result)) {}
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

static_assert(sizeof(gpu::Vertex) == sizeof(MmsDx12SkinVertexV1) &&
    offsetof(gpu::Vertex, position) == offsetof(MmsDx12SkinVertexV1, position) &&
    offsetof(gpu::Vertex, edgeScale) == offsetof(MmsDx12SkinVertexV1, edgeScale) &&
    offsetof(gpu::Vertex, normal) == offsetof(MmsDx12SkinVertexV1, normal) &&
    offsetof(gpu::Vertex, type) == offsetof(MmsDx12SkinVertexV1, type) &&
    offsetof(gpu::Vertex, uv) == offsetof(MmsDx12SkinVertexV1, uv) &&
    offsetof(gpu::Vertex, edgeEnabled) == offsetof(MmsDx12SkinVertexV1, edgeEnabled) &&
    offsetof(gpu::Vertex, material) == offsetof(MmsDx12SkinVertexV1, material) &&
    offsetof(gpu::Vertex, bones) == offsetof(MmsDx12SkinVertexV1, bones) &&
    offsetof(gpu::Vertex, weights) == offsetof(MmsDx12SkinVertexV1, weights) &&
    offsetof(gpu::Vertex, center) == offsetof(MmsDx12SkinVertexV1, center) &&
    offsetof(gpu::Vertex, r0) == offsetof(MmsDx12SkinVertexV1, r0) &&
    offsetof(gpu::Vertex, r1) == offsetof(MmsDx12SkinVertexV1, r1) &&
    offsetof(gpu::Vertex, additionalUv) == offsetof(MmsDx12SkinVertexV1, additionalUv));
static_assert(sizeof(gpu::Bone) == sizeof(MmsDx12SkinBoneV1) &&
    offsetof(gpu::Bone, matrix) == offsetof(MmsDx12SkinBoneV1, matrix) &&
    offsetof(gpu::Bone, quaternion) == offsetof(MmsDx12SkinBoneV1, quaternion) &&
    offsetof(gpu::Bone, stretch) == offsetof(MmsDx12SkinBoneV1, stretch) &&
    offsetof(gpu::Bone, normalMatrix) == offsetof(MmsDx12SkinBoneV1, normalMatrix) &&
    offsetof(gpu::Bone, flags) == offsetof(MmsDx12SkinBoneV1, flags) &&
    offsetof(gpu::Bone, reserved) == offsetof(MmsDx12SkinBoneV1, reserved) &&
    offsetof(gpu::Bone, qdefRotation) == offsetof(MmsDx12SkinBoneV1, qdefRotation));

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
        // Early callbacks run before the host has rendered and transitioned motion to SRV.
        bool motionReady = false;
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
    ComPtr<ID3DBlob> lightingPixelShader[2];
    std::map<ID3D12PipelineState*, ComPtr<ID3D12PipelineState>> lightingPipelines;
    ComPtr<ID3DBlob> projectedVertexShader, projectedPixelShader;
    ComPtr<ID3DBlob> uraEdgeVertexShader;
    std::map<ID3D12PipelineState*, ComPtr<ID3D12PipelineState>> uraEdgePipelines;
    mms::dx12::DepthValueClear scriptDepthClear;
    std::map<std::pair<DXGI_FORMAT, bool>, ComPtr<ID3D12PipelineState>> colorMipPipelines;
    ComPtr<ID3DBlob> gridVertexShader, gridPixelShader;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC gridPipeline{};
    struct ScenePipeline {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
        ComPtr<ID3D12PipelineState> pso;
    };
    std::map<std::tuple<unsigned, unsigned, std::array<DXGI_FORMAT, 4>, DXGI_FORMAT, UINT, UINT>, ScenePipeline> scenePipelines;
    std::map<unsigned, ScenePipeline> mainStencilPipelines;
    bool earlyMaterialOverride = false;
    std::map<std::tuple<unsigned, std::array<DXGI_FORMAT, 4>, DXGI_FORMAT, UINT, UINT, bool, bool>, ScenePipeline> projectedPipelines;
    ComPtr<ID3D12RootSignature> gridRoot;
    std::array<ComPtr<ID3D12PipelineState>,5> gridPso;
    ComPtr<ID3D12PipelineState> rigidDebugPso;
    unsigned sampleIndex=0, allocatedSampleIndex=~0u;
    ComPtr<ID3D12Resource> gridVertices;
    ComPtr<ID3D12RootSignature> sortRoot;
    ComPtr<ID3D12PipelineState> sortPso;
    PlaybackFenceWake playbackWake;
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
        std::array<D3D12_GPU_VIRTUAL_ADDRESS, 2> uploadedUniforms{};
        D3D12_GPU_DESCRIPTOR_HANDLE inputTable{};
        std::array<D3D12_GPU_DESCRIPTOR_HANDLE, 2> samplerTables{};
        bool simpleReplay = false;
        ScriptInputs inputs;
        std::array<ScriptSamplers, 2> samplers{};
        std::array<uint32_t, 2> samplerMasks{};
        unsigned register0Stages = 0;
    };
    MmsDx12EffectClocksV1 effectClocks{};
    uint64_t renderSerial = 0;
    static constexpr unsigned MaterialViewsPerFrame = 30000;
    static constexpr unsigned ProjectedTextureStart = MaterialViewsPerFrame * 3 + 3;
    static constexpr unsigned NullShadowSrv = ProjectedTextureStart + 9;
    static constexpr unsigned HudTextureStart = NullShadowSrv + 1;
    static constexpr unsigned HudTexturesPerFrame = 3;
    // Preserve the reserved HUD SRV slot so later descriptor ranges remain stable.
    static constexpr unsigned HudOverlaySrv = HudTextureStart + HudTexturesPerFrame * 3;
    static constexpr unsigned ScriptDescriptorStart = HudOverlaySrv + 1;
    static constexpr unsigned ScriptDescriptorsPerFrame = 1024 * MMS_DX12_GEOMETRY_EXTENDED_INPUTS;
    static constexpr unsigned BackgroundStart = ScriptDescriptorStart + ScriptDescriptorsPerFrame * 3;
    static constexpr unsigned BackgroundLayers = 2;
    static constexpr unsigned ViewShadowStart = BackgroundStart + BackgroundLayers * 3;
    struct StencilAttachment {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12DescriptorHeap> dsv;
    };
    struct Texture {
        ComPtr<IDirect3DTexture9> source;
        ComPtr<ID3D12Resource> gpu;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        UINT16 levels = 0;
    };
    struct ViewResources {
        std::uint64_t id = 0;
        std::weak_ptr<const ViewLease> lease;
        std::array<float, 16> shadowCoverage{};
        ComPtr<ID3D12DescriptorHeap> rtvs, dsvs;
        ComPtr<ID3D12Resource> color, multisample, depth, indices, keys, constants, projectedConstants, edges, materials;
        std::vector<dx12_detail::AlphaRun> runs;
    };
    struct ViewHistory {
        std::uint64_t id;
        unsigned width, height, samples;
        bool selfShadow, groundShadow;
        ViewportFrameTime time;
        std::array<float, 16> wvp;
        ComPtr<ID3D12Resource> color;
    };
    std::vector<ViewHistory> viewHistory;
    struct ViewModel {
        GpuOutlineAnchor anchor;
        unsigned first, count;
    };
    std::vector<ViewModel> viewModels;
    std::vector<gpu::Material> viewMaterials;
    ComPtr<IDXGIAdapter3> viewAdapter;
    struct Frame {
        std::vector<ViewResources> views;
        // Only a completed frame slot can reuse these targets. The prefix
        // belongs to lists recorded in this submission, in request order.
        std::vector<ViewResources> pluginViews;
        size_t pluginViewCount = 0;
        void DiscardPluginViews(size_t first) noexcept {
            // A discarded list never executed its resource transitions.
            if (pluginViewCount == first) return;
            pluginViews.resize(first);
            pluginViewCount = first;
        }
        ComPtr<ID3D12GraphicsCommandList> viewList;
        // Only this frame slot writes its material range in the shader-visible heap.
        std::vector<const Texture*> materialViews;
        ComPtr<ID3D12Resource> display,displayCapture,color,depth,multisampleColor,resolvedDepth,sourceIndices,indices,constants,capture,sortKeys;
        ComPtr<ID3D12Resource> rtBlas, rtTlas, rtScratch, rtInstance;
        uint64_t resolvedDepthSerial = 0, rtTlasSerial = 0;
        uint32_t rtInstanceCount = 0;
        ComPtr<ID3D12Resource> zplotConstants, offscreenConstants, projectedConstants;
        ComPtr<ID3D12Resource> offscreenProjectedConstants, radianceConstants;
        std::vector<ComPtr<ID3D12Resource>> customViewConstants;
        size_t customViewConstantsUsed = 0;
        ComPtr<ID3D12Resource> fallbackSceneResolve;
        ComPtr<ID3D12Resource> pathOutline, pathOutlineResolve;
        StencilAttachment projectedDepth, mainStencil;
        bool offscreenConstantsReady = false, offscreenProjectedConstantsReady = false;
        D3D12_GPU_VIRTUAL_ADDRESS geometrySource = 0;
        std::array<float, 16> fittedShadowMatrix{};
        // Allocation survives frame-slot reuse. Only publish this frame's
        // fit and the comparison texture actually bound after the pass.
        bool shadowFitted = false;
        ID3D12Resource* sampledShadow = nullptr;
        ComPtr<ID3D12CommandAllocator> allocator, assetAllocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12GraphicsCommandList> effectList, presentList, assetList, beforeLayers;
        std::vector<ComPtr<ID3D12GraphicsCommandList>> layerLists;
        ComPtr<ID3D12Resource> layerBaseCopy;
        ComPtr<ID3D12Resource> rigidDebugVertices;
        UINT64 rigidDebugCapacity = 0;
        ComPtr<ID3D12GraphicsCommandList> timestampList;
        ComPtr<ID3D12GraphicsCommandList> postprocessTail;
        std::vector<ComPtr<ID3D12GraphicsCommandList>> postprocessLists;
        std::vector<ID3D12CommandList*> submission;
        ComPtr<ID3D12Resource> timestamps;
        int timedFrame = 0;
        uint32_t timedSkinQueries = 0, timedBindQueries = 0, timedBindUploads = 0;
        UINT64 timedBindBytes = 0, timedVertexBytes = 0, timedGeometryRevision = 0;
        std::array<UINT64,2> hudAtlasBytes{};
        uint32_t timedVertices = 0, timedSkinSlot = 0, timedVertexCopies = 0, packedModels = 0;
        uint32_t morphModels = 0, positionDispatches = 0, vertexSeedBytes = 0;
        uint32_t morphVertices = 0, checkedVertices = 0;
        bool timingPending = false, timedSkin = false;
        bool timedReadback = false;
        LONGLONG geometryWaitTicks = 0;
        bool timingDisplayCapture = false;
        RECT timedDisplayFrame{}, timedDisplayScene{};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT timedDisplayFootprint{};
        UINT64 timedDisplayBytes = 0;
        unsigned timedWidth = 0, timedHeight = 0;
        unsigned timedSceneSamples = 0, timedProjectedCopies = 0;
        bool timedLayerList = false, timedSrgbCopy = false;
        std::vector<ComPtr<IUnknown>> retained;
        UINT64 done=0;bool indicesReady=false;
        dx12_detail::IndexBufferContent uploadedIndices, syncedIndices;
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
        std::size_t auditRow = SIZE_MAX;
        void ClearRetained() noexcept {
            scriptRecordingError = nullptr;
            shadowFitted = false;
            sampledShadow = nullptr;
            pluginViewCount = 0;
            scriptUniformCursor = 0;
            assetListOpen = false;
            offscreenConstantsReady = offscreenProjectedConstantsReady = false;
            customViewConstantsUsed = 0;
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
    std::optional<bool> wideAssetMips;
    bool checkedLoadingMips = false;
    std::map<std::tuple<DXGI_FORMAT, UINT, UINT>, std::optional<MmsDx12DepthTransferV1>> depthTransferModes;
    bool useSrgbResolve = false;
    ComPtr<ID3D12QueryHeap> timestampHeap;
    UINT64 timestampFrequency = 0;

    // Keep the two sharing policies opt-in for paired profiling.
    enum class ProjectedDepth { Separate, Scene, ThroughProjection };
    static ProjectedDepth ProjectedDepthPolicy() {
        static const auto policy = [] {
            wchar_t value[2]{};
            if (GetEnvironmentVariableW(L"MMS_DX12_SHARED_PROJECTED_DEPTH", value, ARRAYSIZE(value)) == 1) {
                if (value[0] == L'1') return ProjectedDepth::Scene;
                if (value[0] == L'2') return ProjectedDepth::ThroughProjection;
            }
            return ProjectedDepth::Separate;
        }();
        return policy;
    }

    // Mode 3 inserts scene boundaries between shadow and viewport. Modes 1
    // and 2 keep the same four and nine timestamps, with no extra waits.
    enum SceneTick : UINT {
        TargetsReady=5, LayersDone, PreprocessDone, ProjectedDone, OpaqueDone,
        TransparentDone, EdgesDone, ResolveDone, SceneDone, ViewportDepthDone
    };
    // Mode 4 appends the dispatch interval without renumbering scene stamps.
    // Each mode reserves two trailing queries for a split geometry submission.
    static constexpr UINT detailedTicks=9, sceneTicks=ViewportDepthDone+4, skinTicks=sceneTicks+2;
    static constexpr UINT readbackTicks=2;
    static_assert(ViewportDepthDone == frame_rate::audit::GpuClockLog::viewportDepthStamp);
    static_assert(sceneTicks == frame_rate::audit::GpuClockLog::sceneStampCount);
    static UINT FrameTimestampCount() {
        static const UINT count = [] {
            wchar_t value[2]{};
            if (GetEnvironmentVariableW(L"MMS_DX12_GPU_TIMING", value, ARRAYSIZE(value)) != 1) return 0u;
            if (value[0]==L'4') return skinTicks;
            if (value[0]==L'3') return sceneTicks;
            return value[0]==L'2' ? detailedTicks : value[0]==L'1' ? 4u : 0u;
        }();
        return count;
    }
    bool StartFrameTiming(Frame& frame) {
        frame.timingDisplayCapture = false;
        const auto count=FrameTimestampCount();
        if (!count) return false;
        if (!timestampHeap) {
            if (FAILED(skin.Queue()->GetTimestampFrequency(&timestampFrequency)) || !timestampFrequency) return false;
            const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, (count + readbackTicks) * UINT(frames.size()), 0};
            if (FAILED(Device()->CreateQueryHeap(&desc, IID_PPV_ARGS(&timestampHeap)))) return false;
        }
        frame.timedSkinQueries = frame.timedBindQueries = frame.timedBindUploads = 0;
        frame.timedBindBytes = 0;
        frame.timedProjectedCopies = 0;
        frame.timedReadback = false;
        frame.geometryWaitTicks = 0;
        Buffer(frame.timestamps, (count + readbackTicks) * sizeof(UINT64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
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
        const UINT stride = FrameTimestampCount();
        const UINT count = std::min(stride, sceneTicks);
        const UINT first = frame.timedSkin ? 0 : 2;
        const bool splitSkin = frame.timedSkin && stride == skinTicks;
        const UINT end = frame.timedReadback ? stride + readbackTicks : splitSkin ? stride : count;
        const D3D12_RANGE read{first * sizeof(UINT64), end * sizeof(UINT64)}, noWrite{0, 0};
        if (FAILED(frame.timestamps->Map(0, &read, &mapped))) return;
        UINT64 stamps[sceneTicks]{}, dispatch[2]{};
        const auto* values = static_cast<const UINT64*>(mapped);
        std::memcpy(stamps + first, values + first, (count - first) * sizeof(UINT64));
        if (splitSkin) std::memcpy(dispatch, values + sceneTicks, sizeof(dispatch));
        frame_rate::audit::GpuClockLog::GeometryReadback early{};
        if (frame.timedReadback) early = {values[stride], values[stride+1], frame.geometryWaitTicks};
        frame.timestamps->Unmap(0, &noWrite);
        if (!std::is_sorted(stamps+2,stamps+count) || (frame.timedSkin && stamps[1] < stamps[0])) return;
        if (frame.timedReadback && (!early.start || !early.Valid(stamps[1], stamps[2]))) return;
        const auto geometryTicks = early.end - early.start;
        const double scale = 1000.0 / double(timestampFrequency);
        const double skinMs = frame.timedSkin ? (stamps[1] - stamps[0]) * scale : 0;
        const double drawMs = (stamps[count-1] - stamps[2] + geometryTicks) * scale;
        if (frame.auditRow != SIZE_MAX) {
            auto* clock = frame_rate::audit::PublishGpu(frame.auditRow, frame.renderSerial,
                {skinMs, drawMs, frame.timedVertexBytes, frame.hudAtlasBytes[0], frame.hudAtlasBytes[1],
                 frame.timedVertexCopies, frame.positionDispatches, true, frame.vertexSeedBytes});
            if (clock) {
                clock->Publish(frame.auditRow, frame.renderSerial, generation,
                               frame.timedSkin ? stamps[0] : 0, frame.timedSkin ? stamps[1] : 0,
                               stamps[2], stamps[count-1], &early);
                if (count == sceneTicks)
                    clock->PublishScene(frame.auditRow, frame.renderSerial, generation, stamps,
                                        frame.timedSceneSamples, frame.timedProjectedCopies,
                                        frame.timedLayerList, frame.timedSrgbCopy, splitSkin ? dispatch : nullptr);
            }
        }
        if (count>=detailedTicks) {
            const auto elapsed=[&](UINT i) { return (stamps[i]-stamps[i-1])*scale; };
            const auto serial=static_cast<unsigned long long>(frame.renderSerial);
            const UINT sceneEnd = count == sceneTicks ? UINT(SceneDone) : 5u;
            const UINT viewportEnd = count - 3;
            if (count==sceneTicks) {
                runtime_log::Trace("dx12-gpu-scene serial=%llu targets_ms=%.4f layers_ms=%.4f preprocess_ms=%.4f"
                    " projected_ms=%.4f opaque_ms=%.4f transparent_ms=%.4f edges_ms=%.4f resolve_ms=%.4f finish_ms=%.4f"
                    " samples=%u layer_list=%u srgb_copy=%u projected_copies=%u viewport_depth_ms=%.4f",
                    serial,elapsed(TargetsReady),elapsed(LayersDone),elapsed(PreprocessDone),elapsed(ProjectedDone),
                    elapsed(OpaqueDone),elapsed(TransparentDone),elapsed(EdgesDone),elapsed(ResolveDone),elapsed(SceneDone),
                    frame.timedSceneSamples,unsigned(frame.timedLayerList),unsigned(frame.timedSrgbCopy),frame.timedProjectedCopies,
                    elapsed(ViewportDepthDone));
            }
            runtime_log::Trace("dx12-gpu-stages serial=%llu geometry_ms=%.4f shadow_ms=%.4f scene_ms=%.4f"
                " viewport_ms=%.4f post_ms=%.4f hud_ms=%.4f",
                serial,elapsed(3)+geometryTicks*scale,elapsed(4),(stamps[sceneEnd]-stamps[4])*scale,
                (stamps[viewportEnd]-stamps[sceneEnd])*scale,elapsed(viewportEnd+1),elapsed(viewportEnd+2));
        }
        runtime_log::Trace("dx12-gpu-frame frame=%d serial=%llu size=%ux%u gpu_ms=%.4f skin_ms=%.4f render_ms=%.4f"
            " skin_queries=%u bind_queries=%u bind_uploads=%u bind_bytes=%llu"
            " vertex_bytes=%llu vertices=%u geometry_revision=%llu skin_slot=%u vertex_copies=%u packed_models=%u"
            " morph_models=%u position_dispatches=%u morph_vertices=%u checked_vertices=%u submit_gap_ms=%.4f"
            " sprite_bytes=%llu text_bytes=%llu vertex_seed_bytes=%u",
            frame.timedFrame, static_cast<unsigned long long>(frame.renderSerial), frame.timedWidth, frame.timedHeight,
            skinMs + drawMs, skinMs, drawMs, frame.timedSkinQueries, frame.timedBindQueries,
            frame.timedBindUploads, static_cast<unsigned long long>(frame.timedBindBytes),
            static_cast<unsigned long long>(frame.timedVertexBytes), frame.timedVertices,
            static_cast<unsigned long long>(frame.timedGeometryRevision), frame.timedSkinSlot,
            frame.timedVertexCopies, frame.packedModels, frame.morphModels, frame.positionDispatches,
            frame.morphVertices, frame.checkedVertices,
            frame.timedSkin && stamps[2]>=stamps[1] ? (stamps[2]-stamps[1]-geometryTicks)*scale : 0.0,
            frame.hudAtlasBytes[0], frame.hudAtlasBytes[1], frame.vertexSeedBytes);
    }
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
        MmsDx12GeometryInputV1 diffuseTexture{}, sphereTexture{}, toonTexture{};
        bool diffuseAlpha, modelEffect;
        bool outlineOverlay = false;
        unsigned modelSlot, materialIndex, vertexBase;
        bool accessory = false, carrierOnly = false;
        bool capturedEffectGeometry = false;
        unsigned accessoryOrder = 0;
        MmsDx12TextureModulationV1 modulation = neutralModulation;
        MmsMmeDrawCountsV1 counts{};
        bool NeedsSort() const noexcept { return alpha && count > 3; }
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
    dx12_detail::ViewportIndexHistory indexHistory;
    std::uint64_t indexRevision = 0;
    std::vector<Draw> draws;
    bool hasFixedToonDraw = false;
    MmsDx12SamplerStateSnapshotV1 samplerSnapshot{};
    struct TechniqueSamplers {
        std::vector<NativeSamplerWrite> writes;
        std::optional<MmsDx12SamplerStateSnapshotV1> plain, tail, toon;
    };
    // Technique names below are string literals. A nested selector can insert
    // another technique without invalidating the outer selector's snapshot.
    std::map<std::string_view, TechniqueSamplers> frameSamplers;

    const MmsDx12SamplerStateSnapshotV1& DrawSamplerState(MMDApp& app, const Draw& draw, uint32_t mode) {
        const bool tail = draw.accessory && int(draw.accessoryOrder) >= app.AccessoryRenderSplitOrder();
        const bool body = mode == MMS_DX12_GEOMETRY_OBJECT || mode == MMS_DX12_GEOMETRY_OBJECT_SS;
        const bool toon = !draw.accessory && ((body && !draw.mmeShaderMaterial) ||
            (mode == MMS_DX12_GEOMETRY_EDGE && hasFixedToonDraw));
        const char* technique = nullptr;
        if (mode == MMS_DX12_GEOMETRY_ZPLOT) technique = "ZValuePlotTec";
        else if (mode == MMS_DX12_GEOMETRY_EDGE && draw.mmeShaderOutline) technique = "ColorRenderTec";
        else if (mode == MMS_DX12_GEOMETRY_OBJECT_SS) {
            if (draw.accessory) {
                technique = draw.diffuseTexture.resource ?
                    (draw.sphereTexture.resource ? "DiffuseBSSphiaTexTec" :
                        draw.sphereMode ? "DiffuseBSSphiaTec" : "DiffuseBSTextureTec") :
                    "DiffuseBufferShadowTec";
            } else if (draw.diffuseTexture.resource) {
                technique = draw.sphereTexture.resource ?
                    (draw.sphereMode == 3 ? "BShadowTextureTexCd2Tec" : "BShadowSphiaTextureTec") :
                    "BShadowTextureTec";
            } else technique = draw.sphereTexture.resource ?
                (draw.sphereMode == 3 ? "BShadowTexCd2Tec" : "BShadowSphiaTec") : "BufferShadowTec";
        }
        if (!technique && !tail && !toon) return samplerSnapshot;
        const auto [entry, added] = frameSamplers.try_emplace(technique ? technique : "");
        auto& states = entry->second;
        if (added && technique) states.writes = CaptureStockSamplerWrites(app.Renderer()->effect, technique);
        if (!tail && !toon && states.writes.empty()) return samplerSnapshot;
        auto& cached = tail ? states.tail : toon ? states.toon : states.plain;
        if (cached) return *cached;

        auto& snapshot = cached.emplace(samplerSnapshot);
        const auto write = [&](DWORD slot, D3DSAMPLERSTATETYPE type, DWORD value) {
            WriteNativeSamplerState(snapshot, slot, type, value);
        };
        if (tail) WriteModelTailSamplerAddress(write);
        if (toon) WriteModelToonSamplerAddress(write);
        for (const auto& [slot, type, value] : states.writes) write(slot, type, value);
        return snapshot;
    }

    struct VertexRange {
        unsigned first, count;
        std::array<std::uint64_t, 5> binding;
        bool operator==(const VertexRange& other) const {
            return first == other.first && count == other.count && binding == other.binding;
        }
    };
    std::vector<VertexRange> shadowModelRanges;
    bool hasShadowGeometry = false;
    std::vector<MmsDx12DeformerRangeV1> deformerRanges;
    // Record the span of existing draws during Gather. Only a consumer of
    // this particular model pays to materialize the public, compact table.
    struct DeformerMaterials {
        std::vector<MmsDx12DeformerMaterialRangeV1> ranges;
        // The upload revision covers other models and accessories too. Retain
        // only queried slices for an exact comparison when that key changes.
        std::vector<unsigned> previousIndices;
        uint64_t indicesRevision = 0, revision = 0;
        unsigned first = 0, count = 0;
        bool prepared = false;
    };
    std::array<DeformerMaterials, kModelSlotCount> deformerMaterials{};
    size_t firstModelDraw = 0;
    uint64_t materialTopologyRevision = 0;
    const FrameDataContext* activeDeformer = nullptr;

    MmsResult QueryDeformerMaterials(void* output, uint32_t size) noexcept {
        if (!output && !size) return MMS_OK;
        if (!output || size != sizeof(MmsDx12DeformerMaterialsV1)) return MMS_E_ARGUMENT;
        auto& out = *static_cast<MmsDx12DeformerMaterialsV1*>(output);
        if (out.h.size != sizeof(out) || out.h.major != 1 || out.h.minor) return MMS_E_VERSION;
        if (out.rangeIndex >= deformerRanges.size()) return MMS_E_ARGUMENT;
        const auto& range = deformerRanges[out.rangeIndex];
        auto& cache = deformerMaterials[range.modelSlot];
        if (!cache.prepared) {
            const auto first = firstModelDraw + cache.first;
            if (!cache.count || first > draws.size() || cache.count > draws.size() - first ||
                range.indexOffset > indices.size() || range.indexCount > indices.size() - range.indexOffset)
                return MMS_E_NOT_READY;
            bool changed = !cache.revision || cache.ranges.size() != cache.count;
            const auto begin = indices.begin() + range.indexOffset;
            const auto end = begin + range.indexCount;
            const bool checkIndices = cache.indicesRevision != indexRevision ||
                cache.previousIndices.size() != range.indexCount ||
                (!cache.ranges.empty() && cache.ranges.front().indexOffset != range.indexOffset);
            try {
                if (checkIndices && !std::equal(begin, end, cache.previousIndices.begin(), cache.previousIndices.end())) {
                    cache.previousIndices.assign(begin, end);
                    cache.revision = 0;
                    changed = true;
                }
                cache.ranges.resize(cache.count);
            } catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
              catch (const std::length_error&) { return MMS_E_MEMORY; }
            unsigned cursor = range.indexOffset;
            for (unsigned i = 0; i < cache.count; ++i) {
                const auto& draw = draws[first + i];
                if (draw.accessory || draw.carrierOnly || draw.modelSlot != range.modelSlot ||
                    draw.materialIndex != i || draw.first != cursor) {
                    cache.revision = 0;
                    return MMS_E_NOT_READY;
                }
                auto& item = cache.ranges[i];
                if (item.indexOffset != cursor || item.indexCount != draw.count) {
                    item = {cursor, draw.count};
                    changed = true;
                }
                cursor += draw.count;
            }
            if (changed) cache.revision = ++materialTopologyRevision;
            cache.indicesRevision = indexRevision;
            cache.prepared = true;
        }
        out.materialCount = cache.count;
        out.materials = cache.ranges.data();
        out.indices = indices.data();
        out.topologyRevision = cache.revision;
        return MMS_OK;
    }

    struct SkinSource {
        const void* vertices = nullptr;
        const void* base = nullptr;
        std::array<const void*, 5> uv{};
        std::array<int, 5> uvCounts{};
        MmsObjectRef object{};
        uint64_t revision = 0;
        unsigned vertexCount = 0, boneCount = 0, materialCount = 0, baseCount = 0, additionalUv = 0;
        bool pmx = false;
        bool operator==(const SkinSource& other) const noexcept {
            return object.id.lo == other.object.id.lo && object.id.hi == other.object.id.hi &&
                object.generation == other.object.generation && revision == other.revision && vertices == other.vertices &&
                vertexCount == other.vertexCount && boneCount == other.boneCount && materialCount == other.materialCount &&
                pmx == other.pmx && base == other.base && baseCount == other.baseCount &&
                additionalUv == other.additionalUv && uv == other.uv && uvCounts == other.uvCounts;
        }
    };
    struct DeformerSkin {
        unsigned boneOffset = 0, boneCount = 0, materialOffset = 0, materialCount = 0;
        SkinSource source;
        ComPtr<ID3D12Resource> bind;
        bool retained = false;
    };
    std::array<DeformerSkin, kModelSlotCount> deformerSkin{};
    gpu::Ticket deformerTicket{};

    // Bind data is model-local and immutable. Never overwrite an upload heap
    // referenced by another frame, even if the replacement has the same size.
    MmsResult BindVertices(const FrameDataContext& context, const MmsDx12DeformerRangeV1& range,
                           DeformerSkin& row) {
        const auto* raw = context.app->ModelSlot(range.modelSlot);
        SkinSource source;
        if (!raw || !plugins::ReadSkinBindingRevision(raw, range.object, source.revision)) return MMS_E_STALE;
        const auto& m = *mdl::Mdl(raw);
        if (!display_preview::Visible(m) || m.vertexCount != range.vertexCount || m.boneCount != row.boneCount ||
            m.materialCount != row.materialCount) return MMS_E_STALE;
        source.object = range.object;
        source.vertexCount = m.vertexCount;
        source.boneCount = m.boneCount;
        source.materialCount = m.materialCount;
        source.pmx = m.physicsMode == 2;
        source.vertices = source.pmx ? static_cast<const void*>(m.pmxVertices) : m.rawVertices;
        source.base = m.morph0Table;
        source.baseCount = m.morph0Count;
        if (source.pmx) {
            source.additionalUv = m.pmxAdditionalUvCount;
            for (unsigned i = 0; i < source.uv.size(); ++i) {
                source.uv[i] = m.uvMorphTables.byFamily[i];
                source.uvCounts[i] = m.uvMorphCounts.byFamily[i];
            }
        }
        if (!row.bind || !(row.source == source)) {
            std::vector<gpu::Vertex> vertices;
            if (!PrepareGpuBindVertices(raw, vertices)) return MMS_E_NOT_READY;
            ComPtr<ID3D12Resource> next;
            const auto bytes = vertices.size() * sizeof(vertices.front());
            Upload(next, vertices.data(), bytes);
            if (auto& frame = frames[context.slot]; frame.timestamps) {
                ++frame.timedBindUploads;
                frame.timedBindBytes += bytes;
            }
            row.bind = std::move(next);
            row.source = source;
            row.retained = false;
        }
        if (!row.retained) {
            if (auto status = Frame::Retain(&frames[context.slot], row.bind.Get())) return status;
            row.retained = true;
        }
        return MMS_OK;
    }

    MmsResult QueryDeformerSkinning(const FrameDataContext& context, void* output, uint32_t size) noexcept {
        if (!output && !size) return MMS_OK;
        if (!output || size != sizeof(MmsDx12DeformerSkinningV1)) return MMS_E_ARGUMENT;
        auto& out = *static_cast<MmsDx12DeformerSkinningV1*>(output);
        if (out.h.size != sizeof(out) || out.h.major != 1 || out.h.minor) return MMS_E_VERSION;
        if (out.rangeIndex >= deformerRanges.size() || (out.flags & ~MMS_DX12_SKIN_BIND_VERTICES))
            return MMS_E_ARGUMENT;
        const auto& range = deformerRanges[out.rangeIndex];
        if (auto& frame = frames[context.slot]; frame.timestamps) {
            ++frame.timedSkinQueries;
            if (out.flags & MMS_DX12_SKIN_BIND_VERTICES) ++frame.timedBindQueries;
        }
        auto& row = deformerSkin[range.modelSlot];
        // Skin tickets and presentation slots are separate rings.
        MmsDx12DeformerSkinningV1 value{out.h, out.rangeIndex, out.flags};
        value.vertices = skin.InputResource(deformerTicket);
        value.bones = skin.BoneResource(deformerTicket);
        if (!value.vertices || !value.bones ||
            range.vertexOffset > deformerTicket.count || range.vertexCount > deformerTicket.count - range.vertexOffset ||
            row.boneOffset > packed.bones.size() || row.boneCount > packed.bones.size() - row.boneOffset)
            return MMS_E_NOT_READY;
        value.vertexStride = sizeof(gpu::Vertex);
        value.boneStride = sizeof(gpu::Bone);
        value.boneOffset = row.boneOffset;
        value.boneCount = row.boneCount;
        value.materialOffset = row.materialOffset;
        value.materialCount = row.materialCount;
        value.vertexState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        value.boneState = D3D12_RESOURCE_STATE_GENERIC_READ;
        if (value.flags & MMS_DX12_SKIN_BIND_VERTICES) {
            try {
                if (auto status = BindVertices(context, range, row)) return status;
            } catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
              catch (const std::length_error&) { return MMS_E_MEMORY; }
              catch (...) { return MMS_E_FAILED; }
            value.bindVertices = row.bind.Get();
            value.bindVertexState = D3D12_RESOURCE_STATE_GENERIC_READ;
        }
        out = value;
        return MMS_OK;
    }

    std::optional<ViewportFrameTime> lastDeformation;
    dx12_detail::ViewportDrawTable spareDrawTable;
    ViewportObjectFrames viewportFrames;
    std::vector<MmsDx12TextureModulationV1> viewportCarrierModulations;
    struct ViewportScene {
        uint64_t revision = 0;
        uint64_t radianceRevision = 0, textureRevision = 0;
        uint64_t geometry = 0;
        int timelineFrame = 0;
        unsigned width = 0, height = 0;
        bool sorting = false;
        std::array<float, 22> cameraAndLight{};
        std::vector<gpu::Bone> bones;
        std::vector<MmsDx12ViewportMaterialV1> materials;
        std::vector<MmsDx12ViewportMaterialStyleV1> styles;
        std::vector<MmsDx12ViewportMaterialShadowV1> shadows;
        std::uint64_t indexRevision = 0, accessoryRevision = 0;
        unsigned consecutivePoseChanges = 0;
        bool valid = false;
    } viewportScene;
    std::vector<uint32_t> accessoryState, accessoryScratch;
    std::uint64_t accessoryRevision = 0;
    bool simulatedGeometry = false;
    bool viewportNeedsFrame = false;
    std::string lastViewportDiscardReason;
    // Texture uploads belong to loaded resources, independently of which
    // accessories the current pose draws or where their materials are sorted.
    using TextureSources = std::vector<std::pair<const void*, const void*>>;
    TextureSources textureSources;
    std::vector<std::uint64_t> geometryStamp;
    std::array<PackedVertexSource,kModelSlotCount> modelSources{};
    PackedVertexSource accessorySource;
    PackedVertexHistory vertexHistory;
    MorphVertexChanges morphChanges;
    bool geometryValid = false;
    std::vector<std::uint64_t> accessorySampleRevisions;
    VertexPatchInputs vertexPatches;
    std::uint64_t geometryRevision=0, positionBase=0, tailRevision=0;
    unsigned lastSlot=0;
    struct VideoReadback {
        ComPtr<ID3D12Resource> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 bytes = 0;
    };
    VideoReadbackQueue<VideoReadback> videoReadbacks;
    recording_preview::GpuPreview recordingPreview;
    ULONGLONG nextFallbackPreview = 0;
    bool captureEnabled=false;
    bool previewRetry=false;
    ViewportPreparationWorker preparationWorker;
    Dx12RenderSubmitWorker submitWorker;
    std::atomic<bool> asyncNeedsDrain{false};
    std::atomic<bool> asyncSignalFailed{false};
    std::atomic<bool> lastAsyncPresentDeferred{false};
    ViewportBonePreparation bonePreparation{packed.bones};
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
    static_assert(sizeof(Constants) == constantStride && constantStride == 1024);

    D3DLIGHT9 frameLight{};
    struct FrameEnvironment {
        float lightDirection[3]{};
        bool groundEnabled = false, groundVisible = false, projectedBlend = false;
        D3DMATERIAL9 projected{};
        bool silhouette = false, wireframe = false;
        bool shadowMode2 = false;
        MmsDx12FrameGravityDataV1 gravity{};
        bool gravityValid = false;

        void Capture(MMDApp& app, bool queryGravity) {
            std::copy_n(app.LightDirection(), 3, lightDirection);
            groundEnabled = app.GroundShadowEnabled() != 0;
            groundVisible = groundEnabled && (app.PlaybackActive() || app.UsesViewportTool()) &&
                lightDirection[1] < 0.f && std::all_of(lightDirection, lightDirection + 3,
                    [](float v) { return std::isfinite(v); });
            projectedBlend = app.ProjectedShadowBlendEnabled() != 0;
            projected = app.ProjectedShadowMaterial();
            silhouette = app.antialiasing.silhouetteHullEnabled;
            wireframe = app.WireframeRenderingEnabled() != 0;
            shadowMode2 = app.SelfShadowMode() == 2;
            gravityValid = false;
            if (!queryGravity) return;
            float applied[3]{};
            const auto* physics = app.Physics();
            const auto* world = physics ? physics->world : nullptr;
            if (world) {
                const auto& value = world->getGravity();
                for (unsigned axis = 0; axis < 3; ++axis) applied[axis] = float(value[axis]);
            }
            gravityValid = dx12_detail::FillFrameGravityData(app.GravityDirection(), app.GravityMagnitude(),
                app.GravityNoise(), app.GravityNoiseEnabled() != 0, world ? applied : nullptr, gravity);
        }
    } environment;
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
        MmsMmeMaterialColorsV1 modelColors, accessoryColors;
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

    D3DMATERIAL9 ProjectedMaterial(bool accessory) const {
        if (accessory) {
            const float gray = environment.projected.Ambient.r;
            D3DMATERIAL9 material{};
            material.Diffuse = {gray, gray, gray, .7f};
            material.Ambient = {gray, gray, gray, gray};
            material.Specular.a = 1.f;
            return material;
        }
        auto material = environment.projected;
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

    static float GroundOffset(const float* view) {
        d3dx::D3DXMATRIXF matrix{}, inverse{};
        std::memcpy(&matrix, view, sizeof(matrix));
        return d3dx::Get().inverse(&inverse, nullptr, &matrix) && inverse.m[3][1] < 0.f ? -.1f : .1f;
    }

    std::optional<GroundShadow> GroundProjection(const D3DMATRIX& view) const {
        if (!environment.groundVisible ||
            std::none_of(draws.begin(), draws.end(), [](const Draw& draw) {
                return draw.count && draw.castsGroundShadow;
            }))
            return std::nullopt;

        GroundShadow shadow{};
        const float* light = environment.lightDirection;
        const float y = std::min(light[1], -.001f);
        shadow.projection._11 = shadow.projection._33 = shadow.projection._44 = 1.f;
        shadow.projection._21 = std::clamp(-light[0] / y, -32.f, 32.f);
        shadow.projection._23 = std::clamp(-light[2] / y, -32.f, 32.f);
        shadow.projection._42 = GroundOffset(&view._11);
        shadow.blend = environment.projectedBlend;
        shadow.lightAmbient = frameLight.Ambient;
        shadow.model = ProjectedMaterial(false);
        shadow.accessory = ProjectedMaterial(true);
        auto fixedLight = frameLight;
        fixedLight.Diffuse = {};
        shadow.modelColors = ComposeMmeFixedColors(shadow.model, fixedLight, false);
        shadow.accessoryColors = ComposeMmeFixedColors(shadow.accessory, fixedLight, true);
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
    static unsigned GeometryPipelineIndex(const Draw& draw, bool edge, bool silhouette) {
        if (edge) return silhouette ? silhouetteEdgePipeline : 2;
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

    void UploadGroundConstants(ComPtr<ID3D12Resource>& buffer, Constants value, const GroundShadow& shadow,
                               const float* cameraView = nullptr) {
        auto projection = shadow.projection;
        if (cameraView) projection._42 = GroundOffset(cameraView);
        const auto multiply = [&](float* matrix) {
            auto* target = reinterpret_cast<d3dx::D3DXMATRIXF*>(matrix);
            d3dx::Get().multiply(target, reinterpret_cast<const d3dx::D3DXMATRIXF*>(&projection), target);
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

    Constants GeometryConstants(const D3DMATRIX& wvp, const D3DMATRIX& wv,
                                const float* world, const float* view, const float* projection,
                                unsigned targetWidth, unsigned targetHeight, bool selfShadow) const {
        Constants value{};
        std::memcpy(value.wvp, &wvp, sizeof(wvp));
        std::memcpy(value.wv, &wv, sizeof(wv));
        std::copy_n(environment.lightDirection, 3, value.light);
        std::copy_n(&frameLight.Ambient.r, 3, value.lightColor);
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
        value.lighting[2] = environment.shadowMode2 ? 1.f : 0.f;
        value.lighting[3] = 0.f;
        value.outlineViewport[0] = targetWidth * .5f;
        value.outlineViewport[1] = targetHeight * .5f;
        value.outlineViewport[2] = environment.silhouette ? 1.f : 0.f;
        std::memcpy(value.previousWvp, &wvp, sizeof(wvp));
        std::memcpy(value.motionWvp, &wvp, sizeof(wvp));
        std::memcpy(value.previousWv, &wv, sizeof(wv));
        return value;
    }

    void UploadGeometryConstants(ComPtr<ID3D12Resource>& buffer, Constants value,
                                 std::vector<size_t>* solidOffsets = nullptr, float mainGain = 1.f) {
        constexpr size_t perDraw = 2 * constantStride;
        std::array<float, 16> fixedWorld;
        std::copy_n(value.fxFixedWorld, 16, fixedWorld.begin());
        const float silhouette = value.outlineViewport[2];
        for (unsigned channel = 0; channel < 3; ++channel) {
            value.lightColor[channel] *= mainGain;
            value.lightSpecular[channel] *= mainGain;
        }
        const auto bindLight = [&](Constants& target, bool accessory, bool fixedModel) {
            const auto& diffuse = frameLight.Diffuse;
            const auto& ambient = frameLight.Ambient;
            const float dim = accessory ? .3f : 0.f;
            const float rgb[]{diffuse.r, diffuse.g, diffuse.b};
            const float ambientRgb[]{ambient.r, ambient.g, ambient.b};
            for (unsigned channel = 0; channel < 3; ++channel) {
                target.fxLightDiffuse[channel] = (accessory ? 1.f : fixedModel ? 0.f : rgb[channel]) * mainGain;
                // Fixed PMX lighting stores the key in Ambient instead of Diffuse.
                target.fxLightAmbient[channel] = (ambientRgb[channel] - dim) * (fixedModel && !accessory ? mainGain : 1.f);
            }
        };
        // Keep body and edge offsets stable for plugin and offscreen draws.
        // Only main-view models with potentially solid texels need a second threshold.
        size_t bytes = draws.size() * perDraw;
        if (solidOffsets) {
            solidOffsets->clear();
            for (size_t i = 0; i < draws.size(); ++i) {
                const auto& draw = draws[i];
                if (!draw.alpha || draw.accessory || draw.carrierOnly || !draw.count ||
                    draw.additive || draw.halfTransparentModel || draw.materialAmbient[3] < 1.f) continue;
                if (solidOffsets->empty()) solidOffsets->resize(draws.size());
                (*solidOffsets)[i] = bytes;
                bytes += constantStride;
            }
        }
        // Upload heaps may be write-combined. Build each record on the stack
        // and write it once, without reading previously mapped contents.
        if (!bytes) return;
        Buffer(buffer, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        const D3D12_RANGE noRead{0, 0};
        void* mapped = nullptr;
        Check12(buffer->Map(0, &noRead, &mapped), "map geometry constants");
        struct Mapping {
            ID3D12Resource* resource;
            D3D12_RANGE written;
            ~Mapping() { resource->Unmap(0, &written); }
        } mapping{buffer.Get(), {0, bytes}};
        auto* constants = static_cast<unsigned char*>(mapped);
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
            // Body passes can use the silhouette flag as the minimum alpha
            // in bytes for transparent overlays under fitted outlines.
            value.outlineViewport[2] = silhouette != 0 && draw.outlineOverlay ? float(outline::kOverlayAlphaRef) : silhouette;
            value.objectVertexBase = draw.vertexBase;
            value.halfTransparentModel = draw.halfTransparentModel;
            const auto& tint = draw.mmeShaderMaterial ? draw.modulation : neutralModulation;
            std::copy_n(tint.values[MMS_DX12_SPHERE_TEXTURE_MULTIPLY], 4, value.sphereMultiply);
            std::copy_n(tint.values[MMS_DX12_SPHERE_TEXTURE_ADD], 4, value.sphereAdd);
            std::memcpy(constants + i * perDraw, &value, sizeof(value));
            if (solidOffsets && !solidOffsets->empty() && (*solidOffsets)[i]) {
                auto solid = value;
                solid.outlineViewport[2] = 255.f;
                std::memcpy(constants + (*solidOffsets)[i], &solid, sizeof(solid));
            }
            // Only edge draws can bind the second slot. Leave other slots untouched
            // but keep the stride for offscreen replays.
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
                std::memcpy(constants + i * perDraw + constantStride, &edge, sizeof(edge));
            }
        }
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
            for (unsigned i = 0; i < 3; ++i) colors.egColor[i] *= environment.projected.Ambient.r;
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
        if (shadow) {
            // Keep the device state visible to subsequent fixed-function edges.
            mmeDeviceMaterial = shadow->Material(draw);
            return draw.accessory ? shadow->accessoryColors : shadow->modelColors;
        }
        auto light = frameLight;
        light.Diffuse = {};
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

    // The first referenced vertex selects the packed diffuse bytes, even across subsets.
    const gpu::Material* PackedVertexMaterial(const Draw& draw) const {
        if (draw.first >= indices.size() || indices[draw.first] >= packed.vertices.size()) return nullptr;
        const auto index = packed.vertices[indices[draw.first]].material;
        return index < packed.materials.size() ? &packed.materials[index] : nullptr;
    }

    static float PackedChannel(float value) {
        const float scaled = value * 255.f;
        return scaled >= -2147483648.f && scaled < 2147483648.f ?
            (static_cast<uint32_t>(static_cast<int32_t>(scaled)) & 255u) * (1.f / 255.f) : 0.f;
    }

    static float PackedAlpha(const gpu::Material* material) {
        if (!material) return 0.f;
        return material->pmd || material->opaqueEdge ? 1.f : PackedChannel(material->edgeColor[3]);
    }

    void ReadPackedVertexColor(const Draw& draw, float (&color)[4]) const {
        const auto* material = PackedVertexMaterial(draw);
        if (material && !material->pmd) {
            color[0] = PackedChannel(material->edgeColor[2]);
            color[1] = PackedChannel(material->edgeColor[1]);
            color[2] = PackedChannel(material->edgeColor[0]);
        } else {
            std::fill_n(color, 3, 0.f);
        }
        color[3] = PackedAlpha(material);
    }

    void ReadGroundShadowColor(const Draw& draw, const GroundShadow& shadow, float (&color)[4]) const {
        const auto& material = shadow.Material(draw);
        color[0] = material.Ambient.r * shadow.lightAmbient.r;
        color[1] = material.Ambient.g * shadow.lightAmbient.g;
        color[2] = material.Ambient.b * shadow.lightAmbient.b;
        color[3] = draw.accessory ? material.Diffuse.a : PackedAlpha(PackedVertexMaterial(draw)) * .65f;
    }

    bool needsDrain=false;
    UINT64 retirementMarker=0;
    Native* retiredNext=nullptr;
    bool CanRetire(bool poll) noexcept {
        if (!fence || !event || !skin.Queue()) return true;
        if (!retirementMarker && SUCCEEDED(SignalNext())) retirementMarker=sequence;
        if (retirementMarker) {
            // An earlier wait may have timed out with its event still armed.
            // Collection never registers another event or blocks the UI.
            if (poll) {
                const auto completed=fence->GetCompletedValue();
                if (completed!=UINT64_MAX && completed>=retirementMarker) return true;
            } else if (SUCCEEDED(WaitD3D12Fence(Device(),fence.Get(),retirementMarker,event,10000))) {
                return true;
            }
        }
        return FAILED(Device()->GetDeviceRemovedReason());
    }
    void CloseWindows() noexcept {
        if (window) DestroyWindow(std::exchange(window,nullptr));
        if (presentationWindow) DestroyWindow(std::exchange(presentationWindow,nullptr));
    }
    ~Native() {
        submitWorker.Stop();
        plugins::RetireDx12Postprocess(generation);
        if (videoExportLease) plugins::EndDx12VideoExport(generation);
        else if (pluginUsed) plugins::RetireDx12Viewport(generation);
        if (auto* device = Device(); device && FAILED(device->GetDeviceRemovedReason())) {
            // D3D12CreateDevice cannot replace an adapter's removed device while references remain.
            skinning::RetireD3D12Device(device);
        }
        swap.Reset();
        CloseWindows();
        if(event)CloseHandle(event);
    }
    ID3D12Device* Device(){return skin.Device();}
    void Wait(UINT64 value) {
        if (asyncSignalFailed.load(std::memory_order_acquire))
            throw std::runtime_error("native async signal failed");
        Check12(WaitD3D12Fence(Device(), fence.Get(), value, event, 10000), "native graphics fence");
    }
    // Do not publish a fence value that the queue did not accept. A failed
    // drain can leave the preview alive for a later retry.
    HRESULT SignalNext() {
        const auto result = skin.Queue()->Signal(fence.Get(), sequence + 1);
        if (SUCCEEDED(result)) ++sequence;
        else needsDrain=true;
        return result;
    }
    void WaitAll(){
        submitWorker.Drain();
        if (asyncNeedsDrain.exchange(false)) needsDrain = true;
        for(auto& f:frames)Wait(f.done);
        if(fence&&skin.Queue()){
            Check12(SignalNext(),"native queue drain");
            Wait(sequence);
            needsDrain=false;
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
        if (std::none_of(frames.begin(), frames.end(), [](const auto& frame) {
                return !frame.postprocessLists.empty() || !frame.layerLists.empty();
            }))
            return;
        try { WaitAll(); } catch (...) {
            if (SUCCEEDED(Device()->GetDeviceRemovedReason())) return;
        }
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
    static void WriteUpload(ID3D12Resource* resource, const void* data, size_t first, size_t end) {
        if (first == end) return;
        void* mapped;
        const D3D12_RANGE noRead{0, 0}, written{first, end};
        Check12(resource->Map(0, &noRead, &mapped), "native upload map");
        std::memcpy(static_cast<unsigned char*>(mapped) + first,
                    static_cast<const unsigned char*>(data) + first, end - first);
        resource->Unmap(0, &written);
    }
    void Upload(ComPtr<ID3D12Resource>& r,const void* data,size_t bytes) {
        Buffer(r,bytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        WriteUpload(r.Get(), data, 0, bytes);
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
#include "d3d12_native_background.inc"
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
        wc.hbrBackground=nullptr;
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
        D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=18;
        Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtvs)),"native RTV heap");
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;hd.NumDescriptors=12;Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&dsvs)),"native DSV heap");
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=ViewShadowStart+3;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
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
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC rp = gridPipeline;
            rp.DepthStencilState.DepthEnable = FALSE;
            rp.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            rp.DSVFormat = DXGI_FORMAT_UNKNOWN;
            rp.NumRenderTargets = 1;
            rp.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
            rp.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
            rp.RTVFormats[2] = DXGI_FORMAT_UNKNOWN;
            rp.SampleDesc = {1, 0};
            Check12(Device()->CreateGraphicsPipelineState(&rp, IID_PPV_ARGS(&rigidDebugPso)), "native rigid debug PSO");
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
            InvalidateRect(presentationWindow,nullptr,FALSE);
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
            wideAssetMips.reset();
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
        for(auto& f:frames){f.ClearRetained();f.pluginViews.clear();f.display.Reset();f.color.Reset();f.depth.Reset();f.multisampleColor.Reset();f.resolvedDepth.Reset();f.resolvedDepthSerial=0;}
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
    const Texture& SceneTexture(IDirect3DTexture9* source, Frame& frame) {
        const auto it = textures.find(source);
        if (it != textures.end()) return it->second;
        return textures.emplace(source, UploadSceneTexture(source, frame, true)).first->second;
    }
    // One opportunity to overlap DX9 readback with a pending geometry job.
    // The render thread owns the asset device. Never touch it on the worker.
    void PrepareLoadingMips(MMDApp& app, const std::vector<ViewportModelIndices>& visible) {
        if (checkedLoadingMips || measuredAssetDevice) return;
        checkedLoadingMips = true;
        auto* const renderer = app.Renderer();
        if (visible.empty() || !renderer || !CanMeasureClassicTransfer(renderer->device)) return;
        for (const auto& entry : renderer->resourcePool) {
            if (!entry.heapBuffer) break;
            ComPtr<IDirect3DTexture9> texture;
            D3DSURFACE_DESC desc{};
            if (!entry.comObject || FAILED(entry.comObject->QueryInterface(IID_PPV_ARGS(&texture))) ||
                FAILED(texture->GetLevelDesc(0, &desc)) || !(desc.Usage & D3DUSAGE_AUTOGENMIPMAP) ||
                !classic_mips::NeedsProbe(desc.Width, desc.Height)) continue;
            const auto format = desc.Format == D3DFMT_A8R8G8B8 ? DXGI_FORMAT_B8G8R8A8_UNORM :
                desc.Format == D3DFMT_X8R8G8B8 ? DXGI_FORMAT_B8G8R8X8_UNORM : DXGI_FORMAT_UNKNOWN;
            if (format == DXGI_FORMAT_UNKNOWN || texture->GetLevelCount() != 1 ||
                texture->GetAutoGenFilterType() != D3DTEXF_LINEAR ||
                !mms::dx12::SupportsColorMipmaps(Device(), format)) continue;
            // The pool can retain textures belonging to hidden objects. Check
            // just the first candidate, so the survey stays linear. Other
            // materials (including accessory-only scenes) keep the lazy path.
            const auto* name = static_cast<const wchar_t*>(entry.heapBuffer);
            const bool used = std::any_of(visible.begin(), visible.end(), [&](const auto& source) {
                auto* model = app.ModelSlot(source.slot);
                const auto* materials = mdl::Materials(model);
                if (!materials) return false;
                return std::any_of(materials, materials + mdl::Mdl(model)->materialCount, [&](const auto& m) {
                    return wcscmp(m.texturePath, name) == 0 || wcscmp(m.spherePath, name) == 0;
                });
            });
            if (!used || !name[0] || FindTexture(&app, name) != texture.Get()) return;
            const auto& actual = processor::ActualRenderer();
            const auto reset = classic_msaa::resetGeneration.load(std::memory_order_relaxed);
            const auto measured = classic_mips::MeasureWideFilter(renderer->device, actual.adapterOrdinal);
            // A busy scene or an unknown response must still allow the normal
            // upload-time measurement. Nothing is retained on the DX9 device.
            if (measured.has_value()) {
                measuredAssetDevice = renderer->device;
                measuredAdapterId = actual.adapterId;
                measuredResetGeneration = reset;
                wideAssetMips = measured;
            }
            return;
        }
    }

    bool UseWideAssetMips(UINT width, UINT height) {
        if (!classic_mips::NeedsProbe(width, height)) return false;
        if (!wideAssetMips.has_value())
            wideAssetMips = CanMeasureClassicTransfer(measuredAssetDevice) &&
                classic_mips::MeasureWideFilter(measuredAssetDevice, processor::ActualRenderer().adapterOrdinal).value_or(false);
        return *wideAssetMips;
    }

    Texture UploadSceneTexture(IDirect3DTexture9* source, Frame& frame, bool material = false) {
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
        // The hardware viewport shares the material loader's adapter.
        // Only implicit material mips need to match its hidden reduction filter.
        const bool hardwareMips = generate && levels > 1 && !cpuRequested &&
            source->GetAutoGenFilterType() == D3DTEXF_LINEAR && mms::dx12::SupportsColorMipmaps(Device(), format);
        const bool cpuMips = generate && !hardwareMips;
        if (hardwareMips) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        d.DepthOrArraySize=1;d.MipLevels=UINT16(levels);d.Format=format;d.SampleDesc.Count=1;
        Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&t.gpu)),"native texture");
        t.format = d.Format;
        t.levels = d.MipLevels;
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
        if (hardwareMips) RecordAssetColorMips(frame, uploadCommands, t.gpu.Get(),
            material && UseWideAssetMips(old.Width, old.Height));
        frame.uploads.push_back(upload);return t;
    }
    void WriteTextureView(unsigned slot, ID3D12Resource* resource, DXGI_FORMAT format, UINT levels) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = format;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = levels;
        auto handle = srvs->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += size_t(slot) * srvStep;
        Device()->CreateShaderResourceView(resource, &view, handle);
    }

    MmsDx12GeometryInputV1 Descriptor(IDirect3DTexture9* source, Frame& frame, unsigned slot,
                                      ID3D12Resource* screen = nullptr) {
        const unsigned index = slot % MaterialViewsPerFrame;
        auto& views = frame.materialViews;
        if (index >= views.size()) views.resize(index + 1);
        auto*& bound = views[index];
        if (screen) {
            // A screen copy can be replaced on resize, outside the scene texture pool.
            bound = nullptr;
            WriteTextureView(slot, screen, DXGI_FORMAT_B8G8R8A8_UNORM, 1);
            Check12(Frame::Retain(&frame, screen), "retain native accessory screen texture");
            return {screen, DXGI_FORMAT_B8G8R8A8_UNORM};
        }
        if (!bound || bound->source.Get() != source) {
            const auto& texture = SceneTexture(source, frame);
            WriteTextureView(slot, texture.gpu.Get(), texture.format, texture.levels);
            bound = &texture;
        }
        // Native shaders bind white for absent inputs. Plugins must still see an empty slot.
        return source ? MmsDx12GeometryInputV1{bound->gpu.Get(), bound->format} : MmsDx12GeometryInputV1{};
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
        const bool ground = environment.groundVisible;
        const auto split = app.state.accessoryRenderSplitOrder;
        auto groundLight = frameLight;
        groundLight.Diffuse = {};
        // Buffer-only carriers may omit geometry entirely. Resolve the same
        // material maps the geometry renderer uses for its first draw.
        for (const auto& object : viewportFrames->objects) {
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
                    fixedMaterial = ProjectedMaterial(true);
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
            if (!display_preview::Visible(model)) continue;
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
                fixedMaterial = ProjectedMaterial(false);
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
            if (display_preview::Visible(model) && model.vertexCount && model.boneCount && model.materialCount)
                sources.push_back(ModelIndices(slots[order], model));
        }
        return sources;
    }

    struct GatherInputs {
        TextureSources textureSources;
        std::vector<std::uint64_t> stamp;
        std::array<PackedVertexSource,kModelSlotCount> models{};
        PackedVertexSource tail;
        std::bitset<kModelSlotCount> softBodies;
        std::vector<unsigned> accessories;
        std::vector<std::uint64_t> accessorySamples;
        VertexPatchInputs patches;
        bool simulated = false;
    };

    GatherInputs DescribeGeometry(MMDApp* app, const CarrierSlots& carriers, double seconds) {
        GatherInputs inputs;
        inputs.textureSources.reserve(textureSources.size());
        auto& stamp = inputs.stamp;
        auto& accessories = inputs.accessories;
        auto& simulated = inputs.simulated;
        for (unsigned slot = 0; slot < 255; ++slot) {
            auto* accessory = app->AccessorySlot(slot);
            if (!accessory) continue;
            inputs.textureSources.emplace_back(accessory, accessory->mesh);
            if (!accessory->visible || CarrierSlots::Elide(carriers.accessories[slot])) continue;
            if (!native_mesh::AccessoryMesh(accessory)) continue;
            accessories.push_back(slot);
        }
        std::stable_sort(accessories.begin(), accessories.end(), [&](auto a, auto b) {
            return app->AccessorySlot(a)->order < app->AccessorySlot(b)->order;
        });
        for(int i=0;i<kModelSlotCount;++i)if(auto* model=app->ModelSlot(i)){
            if (CarrierSlots::Elide(carriers.models[i])) continue;
            auto& part = inputs.models[i];
            part.first = stamp.size();
            const bool soft = pmx21::HasSoftBodies(model);
            if (soft) inputs.softBodies.set(i);
            simulated |= soft;
            const auto& m=*mdl::Mdl(model);
            inputs.textureSources.emplace_back(model, m.materials);
            const auto visible = display_preview::Visible(m);
            if (visible && mesh_bake_cache::DescribeNativeMeshPlayback(model, seconds,
                inputs.patches.revision, inputs.patches.samples)) inputs.patches.models.set(i);
            // A committed in-place vertex/weight edit must refresh the actual
            // skinning stream even when no animated morph value changed.
            uint64_t bindingRevision = 0;
            const auto modelGeneration = plugins::ReadSkinBindingRevision(model, {}, bindingRevision);
            // Store the generation first so Gather can fill a newly registered identity.
            stamp.insert(stamp.end(),{modelGeneration, app->SceneGeneration(),
                std::uint64_t(i), std::uint64_t(reinterpret_cast<uintptr_t>(model)),
                bindingRevision, soft, m.physicsMode, m.pmxAdditionalUvCount, m.morph0Count,
                std::uint64_t(reinterpret_cast<uintptr_t>(m.morphs)), m.morphCount,
                std::uint64_t(reinterpret_cast<uintptr_t>(m.morph0Table)),
                std::uint64_t(reinterpret_cast<uintptr_t>(m.pmxVertices)),
                std::uint64_t(reinterpret_cast<uintptr_t>(m.rawVertices)),
                m.vertexCount,m.boneCount,m.materialCount,std::uint64_t(m.comboSelIndex),visible});
            if (m.physicsMode == 2) for (unsigned family = 0; family < 5; ++family) {
                stamp.push_back(reinterpret_cast<uintptr_t>(m.uvMorphTables.byFamily[family]));
                stamp.push_back(static_cast<uint64_t>(m.uvMorphCounts.byFamily[family]));
            }
            for(std::uint32_t j=0;j<m.morphCount;++j){std::uint32_t bits;memcpy(&bits,&mdl::Morphs(model)[j].value,4);stamp.push_back(bits);}
            part.last = stamp.size();
        }
        inputs.tail.first = stamp.size();
        for (const auto slot : accessories) {
            auto* accessory = app->AccessorySlot(slot);
            const auto& source = GetAccessoryMesh(slot, *accessory, app->Renderer()->device);
            const auto* replay = PrepareAccessoryReplay(*app, *accessory, slot, source, seconds);
            stamp.insert(stamp.end(), {uint64_t(slot), uint64_t(reinterpret_cast<uintptr_t>(source.source.Get())),
                uint64_t(source.vertices.size()), uint64_t(source.subsets.size())});
            inputs.accessorySamples.push_back(replay ? replay->revision : 0);
        }
        inputs.tail.last = stamp.size();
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

    size_t Gather(MMDApp* app,const float world[16],Frame& f,unsigned frameSlot,
                bool cacheBones, frame_rate::audit::NativeStageLog::Recycle* timing,
                const std::vector<ViewportModelIndices>& indexSources,
                const ViewportIndexPreparation::Topology* topology, const CarrierSlots& carriers,
                GatherInputs& inputs, bool geometry, bool preparedVertices, double seconds, bool gpuDeformers,
                bool captureViews) {
        auto& bones = bonePreparation.Begin(cacheBones);
        viewModels.clear();
        packed.materials.clear();draws.clear();
        hasFixedToonDraw = false;
        shadowModelRanges.clear();
        deformerRanges.clear();
        hasShadowGeometry = false;
        packed.parameters={0,false,false,true};
        // PMD and accessory vertices have zero-filled additional UVs. Check
        // every PMX source, even when its packed vertices are being reused.
        packed.parameters.omitAdditionalUv=true;
        packed.parameters.smoothOutline=app->antialiasing.silhouetteHullEnabled;
        simulatedGeometry = inputs.simulated;
        f.packedModels = f.morphModels = 0;
        f.morphVertices = f.checkedVertices = 0;
        const bool canReuse = geometryValid;
        std::vector<gpu::Vertex> prepared;
        if (geometry) {
            // A failed gather may have replaced only part of the CPU stream.
            // Publish the new dependency keys only after the entire gather.
            geometryValid = false;
            if (!canReuse) packed.vertices.clear();
            if (!vertexPatches.SameBinding(inputs.patches)) aaSamples = 0;
            ++geometryRevision;
            if (preparedVertices) vertexPreparation.Publish(*app, prepared);
        }
        packed.parameters.geometryRevision=geometryRevision;
        if (inputs.textureSources != textureSources) {
            WaitAll();
            aaSamples = 0;
            // Insertion keeps map nodes stable. Drop all borrowed nodes before erasing any.
            for (auto& frame : frames) frame.materialViews.clear();
            textures.clear();
            ++textureCacheRevision;
            for (int slot = 0; slot < kModelSlotCount; ++slot)
                if (!app->ModelSlot(slot)) {
                    deformerMaterials[slot] = {};
                    deformerSkin[slot] = {};
                }
            textureSources = std::move(inputs.textureSources);
        }
        unsigned vertexBase=0;
        const bool drawOutlines = (app->PlaybackActive() || app->UsesViewportTool()) &&
                                  !app->WireframeRenderingEnabled();
        const bool modelEffectFrame = UseEffectModelRenderer(app);
        indexHistory.Begin(indices, topology ? &topology->indices : nullptr, topology ? topology->revision : 0);
        for (const auto& source : indexSources) {
            const unsigned slot = source.slot;
            auto* model = app->ModelSlot(slot);
            auto& m = *mdl::Mdl(model);
            if (source.pmx && m.pmxAdditionalUvCount) packed.parameters.omitAdditionalUv=false;
            const unsigned base=vertexBase,boneBase=unsigned(bones.written),materialBase=unsigned(packed.materials.size());
            auto& part = inputs.models[slot];
            part.vertexBase = base;
            part.boneBase = boneBase;
            part.materialBase = materialBase;
            // Always regenerate live patches, including the first unpatched frame.
            const bool repack = geometry && (preparedVertices || !canReuse || inputs.softBodies.test(slot) ||
                vertexPatches.models.test(slot) || inputs.patches.models.test(slot) ||
                !part.Matches(modelSources[slot], inputs.stamp, geometryStamp, m.morphCount));
            // Only the trailing morph weights can change on this path.
            // Preserve the full evaluation order, reusing the rebased fields.
            if (geometry && !repack && !part.Matches(modelSources[slot], inputs.stamp, geometryStamp)) {
                ++f.morphModels;
                RefreshGpuVertexMorphs(model, &morphChanges);
                if (vertexHistory.UpdateMorphs(packed.vertices,base,m,geometryRevision,&morphChanges))
                    positionBase=geometryRevision;
                f.morphVertices+=m.vertexCount;
                f.checkedVertices+=vertexHistory.LastMorphScanCount();
            }
            LARGE_INTEGER beforeInput{}, afterInput{};
            if (timing) QueryPerformanceCounter(&beforeInput);
            if (!PrepareGpuModelInput(app, model, world, one, repack && !preparedVertices, &bones))
                throw std::runtime_error("Native model has an unsupported skinning type");
            if (timing) {
                QueryPerformanceCounter(&afterInput);
                timing->modelInputTicks += afterInput.QuadPart - beforeInput.QuadPart;
            }
            vertexBase+=m.vertexCount;
            hasShadowGeometry |= m.vertexCount && !(carriers.models[slot] & MMS_DX12_CARRIER_CONSUME);
            if (repack) {
                positionBase=geometryRevision;
                ++f.packedModels;
                gpu::Vertex* src;
                if (preparedVertices) {
                    if (base > prepared.size() || m.vertexCount > prepared.size() - base)
                        throw std::runtime_error("Missing prepared model vertex stream");
                    src = prepared.data() + base;
                } else {
                    src = one.vertices.data();
                    const auto n = static_cast<int>(m.vertexCount);
                    const unsigned boneCount = m.boneCount;
                    if (n >= 16384) {
#pragma omp parallel for schedule(static)
                        for (int i = 0; i < n; ++i)
                            RebaseGpuVertex(src[i], boneCount, boneBase, materialBase);
                    } else {
                        for (int i = 0; i < n; ++i)
                            RebaseGpuVertex(src[i], boneCount, boneBase, materialBase);
                    }
                }
                if (inputs.patches.models.test(slot))
                    ApplyNativeVertexPatch(model, seconds, src, m.vertexCount);
                vertexHistory.Update(packed.vertices, base, src, m.vertexCount, geometryRevision);
            }
            if (captureViews) viewModels.push_back({GpuOutlineAnchor::Capture(model), materialBase,
                static_cast<unsigned>(one.materials.size())});
            packed.materials.insert(packed.materials.end(),one.materials.begin(),one.materials.end());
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
                Draw draw{};draw.first=first+consumed;draw.count=count;draw.textureSlot=frameSlot*MaterialViewsPerFrame+unsigned(draws.size())*3;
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
                    (pmx && m.pmxAdditionalUvCount && (mat.flags & 0x20)) ||
                    maps.diffuseAlpha || (maps.sphereMode && maps.sphereAlpha);
                auto* toon=ResolveModelToonTexture(app,app->Renderer(),m,mat);
                draw.diffuseTexture = Descriptor(maps.diffuse, f, draw.textureSlot);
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
                // All model edges inherit the toon address mode if any fixed-function
                // model subset is visible, even when that subset has no edge of its own.
                if (!useEffect && count && draw.materialAmbient[3] > 0) hasFixedToonDraw = true;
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
                draw.outlineOverlay = drawOutlines && draw.alpha && outline::IsOverlay(m, mat);
                if (draw.edge && draw.count) ReadEdgeColor(*app, draw, mat, pmx, modelEffectFrame);
                draw.twoSided=(!pmx&&draw.materialAmbient[3]<1)||(pmx&&(mat.flags&1));draw.additive=m.postLoadFlag2!=0;
                draws.push_back(draw);consumed+=count;}
            // The next drawable model can be separated by carriers or followed by accessories.
            if (gpuDeformers && consumed && m.vertexCount && !(carriers.models[slot] & MMS_DX12_CARRIER_CONSUME)) {
                auto& range = deformerRanges.emplace_back();
                // Read the live generation even when the model's geometry was reused.
                range.object = plugins::SceneObjectIdentity(model);
                if (geometry) inputs.stamp[part.first] = range.object.generation;
                range.modelSlot = static_cast<uint32_t>(slot);
                range.vertexOffset = base;
                range.vertexCount = m.vertexCount;
                range.indexOffset = first;
                range.indexCount = consumed;
                auto& streams = deformerSkin[slot];
                streams.boneOffset = boneBase;
                streams.boneCount = m.boneCount;
                streams.materialOffset = materialBase;
                streams.materialCount = static_cast<unsigned>(one.materials.size());
                streams.retained = false;
                auto& table = deformerMaterials[slot];
                table.first = static_cast<unsigned>(draws.size()) - m.materialCount;
                table.count = m.materialCount;
                table.prepared = false;
            }
            if (m.vertexCount && m.indexCount && !app->ModelNonDisplayMode()) {
                // DescribeGeometry starts each model stamp with its generation,
                // scene, slot, address and binding revision. Exclude live morphs.
                VertexRange range{base, m.vertexCount, {}};
                std::copy_n(inputs.stamp.data() + part.first, range.binding.size(), range.binding.begin());
                shadowModelRanges.push_back(range);
            }
        }
        bonePreparation.Finish();
        if (timing) {
            timing->reusedBones = static_cast<unsigned>(bones.reused);
            timing->packedBones = static_cast<unsigned>(bones.written - bones.reused);
        }
        // Material spans can cover fewer indices than their model owns.
        // Capture the actual prefix before appending any accessory geometry.
        const auto modelIndexCount = indices.size();
        auto& tail = inputs.tail;
        tail.vertexBase = vertexBase;
        tail.boneBase = static_cast<unsigned>(packed.bones.size());
        tail.materialBase = static_cast<unsigned>(packed.materials.size());
        const bool rebuildTail = geometry && (!canReuse || inputs.accessorySamples != accessorySampleRevisions ||
            !tail.Matches(accessorySource, inputs.stamp, geometryStamp));
        const auto retained = rebuildTail && canReuse
            ? MatchingAccessoryPrefix(tail, inputs.stamp, inputs.accessorySamples,
                                      accessorySource, geometryStamp, accessorySampleRevisions)
            : 0;
        if (rebuildTail) tailRevision=geometryRevision;
        // Even an unchanged accessory is not part of the position-only
        // model stream. Keep the original scatter boundary for stale slots.
        packed.parameters.positionPrefix=tail.vertexBase;
        packed.parameters.tailRevision=tailRevision;
        packed.parameters.positionBase=tail.vertexBase ? positionBase : 0;
        auto firstRepacked = vertexBase;
        for (std::size_t i = 0; i < inputs.accessories.size(); ++i) {
            const auto slot = inputs.accessories[i];
            if (rebuildTail && i == retained) packed.vertices.resize(vertexBase);
            auto* accessory = app->AccessorySlot(slot);
            mesh_bake_cache::EntryInfo accessoryBakeInfo;
            const bool capturedAccessoryEffect = mesh_bake_cache::ActiveAt(accessory, seconds) &&
                mesh_bake_cache::InfoAt(accessory, seconds, accessoryBakeInfo) && accessoryBakeInfo.includesLegacyGeometry;
            GatherAccessory(*app, *accessory, slot, vertexBase, rebuildTail && i >= retained, f, frameSlot,
                (carriers.accessories[slot] & MMS_DX12_CARRIER_CONSUME) != 0, modelEffectFrame, capturedAccessoryEffect);
            if (i < retained) firstRepacked = vertexBase;
        }
        // A removal can leave only the common prefix, including an empty tail.
        if (rebuildTail && retained == inputs.accessories.size()) packed.vertices.resize(vertexBase);
        const int split = app->state.accessoryRenderSplitOrder;
        const auto models = std::stable_partition(draws.begin(), draws.end(), [split](const Draw& draw) {
            return draw.accessory && int(draw.accessoryOrder) < split;
        });
        // All model draws precede the accessory tail before the stable partition.
        firstModelDraw = static_cast<size_t>(models - draws.begin());
        if (geometry) {
            if (packed.vertices.size() != vertexBase) throw std::runtime_error("Invalid packed vertex count");
            vertexHistory.Finish(vertexBase, firstRepacked, rebuildTail, geometryRevision);
            geometryStamp = std::move(inputs.stamp);
            modelSources = inputs.models;
            accessorySource = tail;
            accessorySampleRevisions = std::move(inputs.accessorySamples);
            vertexPatches = std::move(inputs.patches);
            geometryValid = true;
        }
        return modelIndexCount;
    }
    bool UpdateAccessoryState(MMDApp& app) {
        auto& state = accessoryScratch;
        state.clear();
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
        if (state == accessoryState) return false;
        state.swap(accessoryState);
        ++accessoryRevision;
        return true;
    }

    uint64_t ViewportSceneRevision(const MmsDx12ViewportFrameV1& frame, const dx12_detail::ViewportDrawTable& table,
                                  int timelineFrame,
                                  bool sorting, bool playback) {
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
        // Update independent snapshots before combining dirty flags. A camera
        // change alone must not recopy bones or any of the material arrays.
        const auto updateRecords = [](auto& previous, const auto& current) {
            if (previous.size() == current.size() && (current.empty() ||
                std::memcmp(previous.data(), current.data(), current.size() * sizeof(current.front())) == 0)) return false;
            previous = current;
            return true;
        };
        const bool poseChanged = updateRecords(state.bones, packed.bones);
        const bool materialsChanged = updateRecords(state.materials, table.materials);
        const bool stylesChanged = updateRecords(state.styles, table.styles);
        const bool shadowsChanged = updateRecords(state.shadows, table.shadows);
        state.consecutivePoseChanges = state.valid && poseChanged
            ? std::min(2u, state.consecutivePoseChanges + 1) : 0;
        const bool surfaceChanged = !state.valid || state.geometry != geometryRevision ||
            state.timelineFrame != timelineFrame || state.textureRevision != textureCacheRevision ||
            state.sorting != sorting || state.indexRevision != indexRevision ||
            poseChanged || materialsChanged || stylesChanged || shadowsChanged ||
            state.accessoryRevision != accessoryRevision ||
            !std::equal(cameraAndLight.begin() + 16, cameraAndLight.end(), state.cameraAndLight.begin() + 16);
        const bool cameraChanged = state.cameraAndLight != cameraAndLight;
        // Only a camera-dependent index sort can move faces between lightmap
        // tiles on a pure camera cut. Screen accumulation still resets as usual.
        if (surfaceChanged || (cameraChanged && sorting && TransparentSortCapacity())) ++state.radianceRevision;
        if (surfaceChanged || state.width != frame.width || state.height != frame.height || cameraChanged) {
            state.geometry = geometryRevision;
            state.textureRevision = textureCacheRevision;
            state.timelineFrame = timelineFrame;
            state.width = frame.width;
            state.height = frame.height;
            state.sorting = sorting;
            state.cameraAndLight = cameraAndLight;
            state.indexRevision = indexRevision;
            state.accessoryRevision = accessoryRevision;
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
    struct PluginRecording {
        Native& renderer;
        Frame& frame;
        D3D12_CPU_DESCRIPTOR_HANDLE colorRtv;
        unsigned slot = 0;
        MmsDx12ViewportFrameV1* layer = nullptr;
        size_t nextList = 0, retainedStart = 0, pluginViewStart = 0;
        uint64_t previousTlasSerial = 0;

        auto& Lists() noexcept { return layer ? frame.layerLists : frame.postprocessLists; }

        static ID3D12GraphicsCommandList* Begin(void* context) noexcept {
            auto& self = *static_cast<PluginRecording*>(context);
            // Reset/Close may still succeed for command lists after removal.
            // Do not hand a removed device or its targets to another plugin.
            if (FAILED(self.renderer.Device()->GetDeviceRemovedReason())) return nullptr;
            auto& frame = self.frame;
            try {
                // Finish can append without allocating after recording starts.
                if (frame.submission.size() == frame.submission.capacity())
                    frame.submission.reserve(frame.submission.size() + 4);
                if (self.nextList == self.Lists().size()) self.Lists().emplace_back();
                auto& list = self.Lists()[self.nextList];
                self.renderer.OpenList(frame, list);
                if (self.slot < self.renderer.frameDataContexts.size())
                    self.renderer.frameDataContexts[self.slot].commands = list.Get();
                if (self.layer) {
                    // Offscreen replay borrows the original scene, not the callback's copy.
                    self.layer->commands = list.Get();
                } else {
                    list->OMSetRenderTargets(1, &self.colorRtv, FALSE, nullptr);
                    SetScriptViewport(list.Get(), self.renderer.width, self.renderer.height);
                }
                self.retainedStart = frame.retained.size();
                self.pluginViewStart = frame.pluginViewCount;
                self.previousTlasSerial = frame.rtTlasSerial;
                return list.Get();
            } catch (...) {
                if (self.slot < self.renderer.frameDataContexts.size())
                    self.renderer.frameDataContexts[self.slot].commands = nullptr;
                if (self.nextList < self.Lists().size()) self.Lists()[self.nextList].Reset();
                return nullptr;
            }
        }
        static bool Finish(void* context, bool recorded) noexcept {
            auto& self = *static_cast<PluginRecording*>(context);
            if (self.slot < self.renderer.frameDataContexts.size())
                self.renderer.frameDataContexts[self.slot].commands = nullptr;
            if (self.layer) {
                self.layer->commands = nullptr;
                if (self.frame.scriptRecordingError) {
                    recorded = false;
                    self.frame.scriptRecordingError = nullptr;
                }
            }
            auto& list = self.Lists()[self.nextList++];
            const auto removed = self.renderer.Device()->GetDeviceRemovedReason();
            const auto closed = FAILED(removed) ? removed : list->Close();
            const bool accepted = recorded && SUCCEEDED(closed);
            if (accepted) self.frame.submission.push_back(list.Get());
            else {
                // Only builds from accepted lists can satisfy a later callback.
                self.frame.rtTlasSerial = self.previousTlasSerial;
                self.frame.retained.resize(self.retainedStart);
                self.frame.DiscardPluginViews(self.pluginViewStart);
            }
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
    unsigned TransparentSortCapacity() const {
        constexpr UINT maxTriangles=1u<<21;
        unsigned capacity=1;
        for (const auto& draw:draws) if (draw.NeedsSort()) {
            const auto triangles=draw.count/3;
            if (triangles>maxTriangles) throw std::runtime_error("Native transparent material too large");
            while (capacity<triangles) capacity*=2;
        }
        return capacity > 1 ? capacity : 0;
    }
#include "d3d12_native_alpha.inc"
    void SortTransparent(ID3D12GraphicsCommandList* commands, const dx12_detail::ViewportMeshSource& mesh,
                         ComPtr<ID3D12Resource>& keys, ID3D12Resource* target,
                         const D3DMATRIX& view, unsigned maxPadded, unsigned mergeFaces) {
        constexpr UINT threads=64;
        InitializeSort();
        Buffer(keys,(UINT64(maxPadded)+mergeFaces)*8,D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        commands->SetPipelineState(sortPso.Get());
        commands->SetComputeRootSignature(sortRoot.Get());
        commands->SetComputeRootShaderResourceView(0,mesh.vertices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(1,mesh.authoredIndices->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(2,keys->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(3,target->GetGPUVirtualAddress());
        D3D12_RESOURCE_BARRIER uav{};
        uav.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        size_t range = 0;
        unsigned depthBase = maxPadded;
        for (unsigned i=0; i<draws.size(); ++i) {
            const auto& draw = draws[i];
            const bool merge = mergeFaces && range < alphaOrder.ranges.size() && alphaOrder.ranges[range].draw == i;
            if (!draw.NeedsSort() && !merge) continue;
            struct Constants { unsigned first,count,padded,mode,k,j,depthBase,reserved; float depth[4]; };
            Constants values{draw.first,draw.count/3,1,0,0,0,merge ? depthBase : 0u,0, {view._13,view._23,view._33,view._43}};
            if (merge) {
                ++range;
                depthBase += values.count;
            }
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
            material.diffuseTexture = draw.diffuseTexture.resource;
        }
        return material;
    }
#include "d3d12_native_mesh_capture.inc"
#include "d3d12_native_geometry_script.inc"

    struct GeometryBatch {
        ID3D12Device* device;
        bool anisoPointMipSupported;
        bool ready = false, scripted = false, preservePathOutline = false;
        MmsDx12GeometryScriptV1 script{};
        std::vector<ComPtr<ID3D12PipelineState>> pipelines;
        std::vector<MmsDx12GeometryCommandV1> commands;
        std::vector<ScriptBindings> bindings;
        Native* uploadOwner = nullptr;
        Frame* uploadFrame = nullptr;

        // A main-target geometry pass can be replayed for disjoint index
        // ranges. Clears, offscreen work and fullscreen effects run once.
        bool CanSplitAlpha() const {
            if (!scripted) return true;
            for (const auto& action : commands) {
                const auto op = action.op & MMS_DX12_GEOMETRY_SCRIPT_OP_MASK;
                if ((op != MMS_DX12_GEOMETRY_SCRIPT_DRAW && op != MMS_DX12_GEOMETRY_SCRIPT_DRAW_BLEND_FACTOR) ||
                    (action.op & MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK) ||
                    (action.depth.view.ptr && action.depth.view.ptr != script.depth.view.ptr)) return false;
                for (unsigned c = 0; c < action.colorCount; ++c)
                    if (action.colors[c].view.ptr != script.colors[c].view.ptr) return false;
            }
            return true;
        }

        void ClearSelection() {
            ready = scripted = false;
            commands.clear();
            bindings.clear();
            pipelines.clear();
        }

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
            // DXFX12 submits an empty edge technique as a script with no
            // commands. Hidden objects use Submit(..., 0) and stay hidden.
            if (!count && batch.preservePathOutline && plugins::SelectingDxfxMaterial()) return MMS_OK;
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
            return {mode, MmeDrawFlags(app, mode, {draw.accessory, draw.diffuseTexture.resource != nullptr,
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
        if (!shadow) {
            gpu.materialTextures[0] = draw.diffuseTexture;
            gpu.materialTextures[1] = draw.sphereTexture;
            gpu.materialTextures[2] = draw.toonTexture;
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
        payload.projectPath = viewportFrames->projectPath.c_str();
        payload.identity = viewportFrames->MaterialIdentity(draw.accessory, draw.modelSlot, draw.materialIndex);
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
        const auto& samplerState = DrawSamplerState(app, draw, mode);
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

    ID3D12PipelineState* UraEdgePipeline(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& base,
                                         ID3D12PipelineState* shell, bool redirected) {
        auto& pipeline = uraEdgePipelines[shell];
        if (!pipeline) {
            if (!uraEdgeVertexShader)
                uraEdgeVertexShader = Compile(kNativeShader, "uraEdgeVS", "vs_5_1");
            auto desc = base;
            desc.VS = {uraEdgeVertexShader->GetBufferPointer(), uraEdgeVertexShader->GetBufferSize()};
            desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
            if (redirected) {
                desc.BlendState.IndependentBlendEnable = TRUE;
                for (unsigned i = 1; i < desc.NumRenderTargets; ++i)
                    desc.BlendState.RenderTarget[i].RenderTargetWriteMask = 0;
            }
            Check12(Device()->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)),
                "native g_UraEdge_03 PSO");
        }
        return pipeline.Get();
    }

    void DrawMaterialGeometry(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands, const Draw& draw,
        GeometryBatch& batch, D3D12_GPU_VIRTUAL_ADDRESS hostConstants,
        ComPtr<ID3D12PipelineState> replacement, ID3D12PipelineState* fallback,
        size_t captureDrawIndex = SIZE_MAX, bool keepSelection = false) {
        // The selector may have submitted a script before declining this material.
        const bool useScript = batch.ready && batch.scripted;
        if (!useScript) {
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
        if (useScript) {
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
                record(pipeline.Get(), true);
                if (!keepSelection) frame.materialPipelines.push_back(std::move(pipeline));
            }
        } else if (replacement) {
            frame.materialPipelines.push_back(std::move(replacement));
            record(frame.materialPipelines.back().Get(), true);
        } else if (fallback) {
            record(fallback, false);
        }
        if (!keepSelection) batch.ClearSelection();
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
        bool radiance = false;
        bool customCamera = false;
        const std::array<bool, kModelSlotCount + 255>* customExclude = nullptr;
        ViewportObjectFrames::Lease objects = native.viewportFrames.Borrow();
        const dx12_detail::ViewportMeshSource* viewMesh = nullptr;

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

    void DescribeViewportMaterials(const ViewportObjectFrame& objects, dx12_detail::ViewportDrawTable& table) const {
        table.Prepare(draws.size());
        for (const auto& draw : draws) {
            if (!draw.count || draw.carrierOnly) continue;
            if (draw.first > indices.size() || draw.count > indices.size() - draw.first)
                throw std::runtime_error("Invalid viewport material range");
            table.materials.push_back(MaterialData(draw));
            table.styles.push_back({draw.toonTexture.resource, draw.sphereTexture.resource, draw.sphereMode,
                offsetof(gpu::Output, additionalUv)});
            // The same MMD material flags the native shadow map obeys, so a
            // plugin can stop shadowing materials the model author excluded.
            table.shadows.push_back({(draw.receivesShadow ? MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW : 0u) |
                (draw.castsShadow ? MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW : 0u)});
            table.identities.push_back(objects.MaterialIdentity(
                draw.accessory, draw.modelSlot, draw.materialIndex));
        }
    }

    void ReadViewportObjects(MMDApp& app, const ViewportFrameTime& time) {
        const auto frame = viewportFrames.Capture(app, time);
        if (mmeModulationScene != time.scene) {
            for (auto& entry : mmeObjectModulation) entry = {};
            mmeModulationScene = time.scene;
        }
        viewportCarrierModulations.clear();
        for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
            auto* raw = app.ModelSlot(slot);
            mmeObjectModulation[slot].SetOwner(raw, raw ? mdl::Materials(raw) : nullptr);
            if (!raw) continue;
            const auto materialCount = frame->drawCounts[viewportCarrierModulations.size()];
            mmeObjectModulation[slot].sceneCounts.subsetCount = int32_t(materialCount);
            auto modulation = neutralModulation;
            if (materialCount && mdl::Mdl(raw)->physicsMode == 2) {
                const auto* materials = mdl::Materials(raw);
                for (uint32_t material = 0; material < materialCount; ++material) {
                    if (!materials[material].faceVertexCount || materials[material].diffuse[3] <= 0) continue;
                    modulation = TextureModulation(raw, material);
                    break;
                }
            }
            viewportCarrierModulations.push_back(modulation);
        }
        for (uint32_t slot = 0; slot < 255; ++slot) {
            const auto* accessory = app.AccessorySlot(slot);
            auto& cache = mmeObjectModulation[kModelSlotCount + slot];
            cache.SetOwner(accessory, accessory ? accessory->mesh : nullptr);
            if (!accessory) continue;
            cache.sceneCounts.subsetCount = int32_t(frame->drawCounts[viewportCarrierModulations.size()]);
            viewportCarrierModulations.push_back(neutralModulation);
        }
    }

    CarrierSlots ReadCarrierSlots() const {
        CarrierSlots slots;
        std::array<uint8_t, kModelSlotCount + 255> consumed{};
        const auto frame = viewportFrames.Borrow();
        const auto count = static_cast<uint32_t>(frame->objects.size());
        plugins::ReadDx12Carriers(frame->projectPath.c_str(), frame->objects.data(), count, consumed.data());
        for (uint32_t i = 0; i < count; ++i) {
            const auto& object = frame->objects[i];
            constexpr auto carrier = MMS_DX12_CARRIER_CONSUME | MMS_DX12_CARRIER_KEEP_GEOMETRY;
            if ((consumed[i] != MMS_DX12_CARRIER_CONSUME && consumed[i] != carrier) ||
                !(object.flags & MMS_DX12_OBJECT_VISIBLE)) continue;
            if (object.kind == MMS_DX12_OBJECT_MODEL) slots.models[object.slot] = consumed[i];
            if (object.kind == MMS_DX12_OBJECT_ACCESSORY) slots.accessories[object.slot] = consumed[i];
        }
        return slots;
    }

    static MmsResult MMS_CALL ReadViewportObject(void* context, uint32_t kind, uint32_t slot,
        const wchar_t* item, int32_t bone, MmsDx12ObjectValueV1* result) noexcept {
        if (!context || !result || result->h.size < sizeof(*result) || bone < -1)
            return MMS_E_ARGUMENT;
        if (result->h.major != 1)
            return kind == MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE || kind == MMS_DX12_OBJECT_SCENE_SAMPLER_STATE
                ? MMS_E_VERSION : MMS_E_ARGUMENT;
        const auto& replay = *static_cast<OffscreenReplay*>(context);
        if (!replay.objects) return MMS_E_NOT_READY;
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
                const auto& light = replay.objects->light;
                if (name == L"Direction") {
                    std::copy_n(&light.Direction.x, 3, result->values);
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
                if (!shadow || replay.objects->projectedBlend) flags |= MMS_DX12_SCENE_BLEND_ENABLED;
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
                    if (const auto* source = replay.objects->Accessory(object.slot)) {
                        std::memcpy(&placement, source->world, sizeof(placement));
                        d3dx::Get().multiply(&world, &placement, &world);
                    }
                }
                std::memcpy(snapshot.world, &world, sizeof(snapshot.world));
                return MMS_OK;
            }
            if (kind == MMS_DX12_OBJECT_MODEL && slot < kModelSlotCount) {
                const auto* pose = replay.objects->Model(slot);
                if (!pose) return MMS_E_NOT_FOUND;
                const float* matrix = nullptr;
                if (bone >= 0) {
                    matrix = pose->Matrix(bone);
                    if (!matrix) return MMS_E_NOT_FOUND;
                } else if (name.empty()) {
                    result->flags |= MMS_DX12_OBJECT_MATRIX;
                } else if (!pose->Find(name, matrix, result->values[12])) {
                    return MMS_E_NOT_FOUND;
                }
                if (matrix) {
                    std::copy_n(matrix, 16, result->values);
                    result->flags = MMS_DX12_OBJECT_MATRIX;
                }
                return MMS_OK;
            }
            if (kind != MMS_DX12_OBJECT_ACCESSORY || slot >= 255 || bone >= 0) return MMS_E_ARGUMENT;
            const auto* accessory = replay.objects->Accessory(slot);
            if (!accessory) return MMS_E_NOT_FOUND;
            if (name.empty()) {
                std::copy_n(accessory->world, 16, result->values);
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
        const bool customCamera = (pass->flags & MMS_DX12_OFFSCREEN_PASS_CUSTOM_CAMERA) != 0;
        const auto finite = [](const auto& v) {
            return std::all_of(std::begin(v), std::end(v), [](float x) { return std::isfinite(x); });
        };
        if (customCamera && (pass->cameraReserved || pass->excludeReserved || !finite(pass->view) || !finite(pass->projection) ||
            pass->excludeCount > MMS_DX12_SCENE_VIEW_EXCLUDE_MAX || (pass->excludeCount && !pass->exclude)))
            return MMS_E_ARGUMENT;
        std::array<bool, kModelSlotCount + 255> excludeMask{};
        if (customCamera) {
            for (uint32_t i = 0; i < pass->excludeCount; ++i) {
                const auto& item = pass->exclude[i];
                const bool accessory = item.objectKind == MMS_DX12_OBJECT_ACCESSORY;
                if ((!accessory && item.objectKind != MMS_DX12_OBJECT_MODEL) ||
                    item.objectSlot >= (accessory ? 255u : kModelSlotCount)) return MMS_E_ARGUMENT;
                excludeMask[(accessory ? kModelSlotCount : 0) + item.objectSlot] = true;
            }
        }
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
        try {
            if (!replay.radiance && !customCamera) return replay.native.DrawOffscreen(replay, validated);
            if (customCamera && !replay.radiance) {
                const auto mul = [](const D3DMATRIX& a, const D3DMATRIX& b) {
                    D3DMATRIX r{};
                    for (int row = 0; row < 4; ++row)
                        for (int col = 0; col < 4; ++col)
                            for (int k = 0; k < 4; ++k)
                                r.m[row][col] += a.m[row][k] * b.m[k][col];
                    return r;
                };
                auto viewReplay = replay;
                auto scene = *replay.scene;
                D3DMATRIX world{}, view{}, projection{}, worldView{}, wvp{};
                std::memcpy(&world, replay.scene->world, sizeof(world));
                std::memcpy(&view, pass->view, sizeof(view));
                std::memcpy(&projection, pass->projection, sizeof(projection));
                worldView = mul(world, view);
                wvp = mul(worldView, projection);
                std::memcpy(scene.view, &view, sizeof(view));
                std::memcpy(scene.projection, &projection, sizeof(projection));
                std::memcpy(scene.worldViewProjection, &wvp, sizeof(wvp));
                std::memcpy(scene.unjitteredWorldViewProjection, &wvp, sizeof(wvp));
                scene.offscreen = &viewReplay;
                viewReplay.scene = &scene;
                viewReplay.worldView = &worldView;
                viewReplay.worldViewProjection = &wvp;
                viewReplay.customCamera = true;
                viewReplay.customExclude = pass->excludeCount ? &excludeMask : nullptr;
                return replay.native.DrawOffscreen(viewReplay, validated);
            }
            // Atlas rasterization replaces clip positions. Give view-dependent
            // material terms a fixed reference eye, never the moving editor camera.
            auto bake = replay;
            auto scene = *replay.scene;
            D3DMATRIX world{}, view{}, projection{}, wvp{};
            world._11 = world._22 = world._33 = world._44 = 1;
            view = world;
            view._42 = -10.f;
            view._43 = 45.f;
            projection._11 = projection._22 = 1.f / 16.f;
            projection._33 = 1.f / 1000.f;
            projection._44 = 1;
            wvp = projection;
            wvp._42 = view._42 * projection._22;
            wvp._43 = view._43 * projection._33;
            std::memcpy(scene.world, &world, sizeof(world));
            std::memcpy(scene.view, &view, sizeof(view));
            std::memcpy(scene.projection, &projection, sizeof(projection));
            std::memcpy(scene.worldViewProjection, &wvp, sizeof(wvp));
            std::memcpy(scene.unjitteredWorldViewProjection, &wvp, sizeof(wvp));
            scene.offscreen = &bake;
            bake.scene = &scene;
            bake.worldView = &view;
            bake.worldViewProjection = &wvp;
            return replay.native.DrawOffscreen(bake, validated);
        }
        catch (...) { return MMS_E_FAILED; }
    }

    static float RadianceMainGain() {
        MmsDx12FrameLayerV1 layer{};
        if (plugins::QueryDx12FrameLayer("dxr.fxKey", layer) != MMS_OK || !layer.color ||
            layer.colorFormat != DXGI_FORMAT_R32_FLOAT || layer.width != 1 || layer.height != 1 ||
            layer.colorState != D3D12_RESOURCE_STATE_GENERIC_READ || layer.blendMode != MMS_DX12_LAYER_BLEND_NONE)
            return 1.f;
        const auto desc = layer.color->GetDesc();
        D3D12_HEAP_PROPERTIES heap{};
        D3D12_HEAP_FLAGS flags{};
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || desc.Width < sizeof(float) ||
            FAILED(layer.color->GetHeapProperties(&heap, &flags)) || heap.Type != D3D12_HEAP_TYPE_UPLOAD) return 1.f;
        const D3D12_RANGE read{0, sizeof(float)}, noWrite{0, 0};
        void* mapped = nullptr;
        if (FAILED(layer.color->Map(0, &read, &mapped))) return 1.f;
        float gain;
        std::memcpy(&gain, mapped, sizeof(gain));
        layer.color->Unmap(0, &noWrite);
        return std::isfinite(gain) && gain >= 0 && gain <= 100 ? gain : 1.f;
    }

    MmsResult DrawOffscreen(OffscreenReplay& replay, const MmsDx12OffscreenPassV1& pass) {
        auto& frame = replay.frame;
        auto* commands = replay.scene->commands;
        const bool hasTargets = (pass.flags & MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS) != 0;
        const bool isCarrier = (pass.flags & MMS_DX12_OFFSCREEN_PASS_CARRIER) != 0;
        const bool defaultFallback = (pass.flags & MMS_DX12_OFFSCREEN_PASS_DEFAULT_FALLBACK) != 0;
        // The lightmap uses a fixed view and its own key intensity. Custom
        // camera replays use their own buffer so offscreenConstants stays intact.
        auto& bodyConstants = [&]() -> ComPtr<ID3D12Resource>& {
            if (replay.radiance) return frame.radianceConstants;
            if (!replay.customCamera) return frame.offscreenConstants;
            if (frame.customViewConstantsUsed == frame.customViewConstants.size())
                frame.customViewConstants.emplace_back();
            return frame.customViewConstants[frame.customViewConstantsUsed++];
        }();
        if (replay.radiance || replay.customCamera || !frame.offscreenConstantsReady) {
            UploadGeometryConstants(bodyConstants,
                GeometryConstants(*replay.worldViewProjection, *replay.worldView,
                    replay.scene->world, replay.scene->view, replay.scene->projection,
                    replay.customCamera ? pass.width : width, replay.customCamera ? pass.height : height,
                    replay.selfShadow), nullptr, replay.radiance ? RadianceMainGain() : 1.f);
            if (!replay.radiance && !replay.customCamera) frame.offscreenConstantsReady = true;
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
            if (replay.customCamera && defaultFallback && replay.app.GroundGridEnabled() &&
                !(pass.flags & MMS_DX12_OFFSCREEN_PASS_SHADOW)) {
                auto* grid = SceneGeometryPipeline(12, targets).pso.Get();
                commands->SetPipelineState(grid);
                commands->SetGraphicsRootSignature(gridRoot.Get());
                commands->SetGraphicsRootShaderResourceView(0, gridVertices->GetGPUVirtualAddress());
                commands->SetGraphicsRoot32BitConstants(1, 16, replay.worldViewProjection, 0);
                commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
                commands->DrawInstanced(static_cast<UINT>(kGroundGrid.size()), 1, 0, 0);
            }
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
                GeometryConstants(*replay.worldViewProjection, *replay.worldView,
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
            const bool silhouette = replay.app.antialiasing.silhouetteHullEnabled;
            const unsigned pipelineIndex = GeometryPipelineIndex(draw, edge, silhouette);
            const auto& pipeline = SceneGeometryPipeline(pipelineIndex, pass.targets).desc;
            MmsDx12OffscreenDrawV1 payload{};
            payload.h = {sizeof(payload), 1, 0};
            payload.identity = replay.objects->MaterialIdentity(draw.accessory, draw.modelSlot, draw.materialIndex);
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
            const auto& samplerState = DrawSamplerState(replay.app, draw, mode);
            SamplerSelection samplerScope(payload.script.scene, samplerState);
            const auto selected = pass.select(pass.user, &payload, replacement.GetAddressOf());
            if (selected == MMS_E_NOT_FOUND && !batch.ready) return MMS_OK;
            if (selected != MMS_OK || (bool(replacement) == batch.ready)) return MMS_E_FAILED;
            if (shadow) prepareProjected();
            const auto constants = shadow ? frame.offscreenProjectedConstants->GetGPUVirtualAddress() +
                shadow->constantsByDraw[record->draw] * constantStride : bodyConstants->GetGPUVirtualAddress() +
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
                if (replay.customExclude && (*replay.customExclude)[(draw.accessory ? kModelSlotCount : 0) + draw.modelSlot])
                    continue;
                const bool edge = phase == DrawPhase::Edge;
                const bool ground = ProjectedPhase(phase);
                const bool transparent = !ground && !edge && draw.alpha;
                if (!EligibleDraw(draw, phase, projected, accessorySplit)) continue;
                const bool silhouette = replay.app.antialiasing.silhouetteHullEnabled;
                const unsigned pipelineIndex = GeometryPipelineIndex(draw, edge, silhouette);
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
                payload.identity = replay.objects->MaterialIdentity(draw.accessory, draw.modelSlot, draw.materialIndex);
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
                const auto& samplerState = DrawSamplerState(replay.app, draw, mode);
                SamplerSelection samplerScope(payload.script.scene, samplerState);
                const auto selected = pass.select(pass.user, &payload, replacement.GetAddressOf());
                ID3D12PipelineState* fallbackPipeline = nullptr;
                if (selected == MMS_E_NOT_FOUND && !batch.ready) {
                    if (!defaultFallback || ground) continue;
                    fallbackPipeline = hasTargets ? SceneGeometryPipeline(pipelineIndex, pass.targets).pso.Get() :
                        nullptr;
                    if (!fallbackPipeline) continue;
                } else if (selected != MMS_OK || (bool(replacement) == batch.ready)) return MMS_E_FAILED;
                const auto hostConstants = ground ? frame.offscreenProjectedConstants->GetGPUVirtualAddress() +
                    projected->constantsByDraw[i] * constantStride : bodyConstants->GetGPUVirtualAddress() +
                    (i * 2 + unsigned(edge)) * constantStride;
                BindDrawTextures(commands, draw, replay.slot, ground);
                if (ground) commands->OMSetStencilRef(payload.state.stencilRef);
                DrawMaterialGeometry(frame, replay.slot, commands, draw, batch, hostConstants, std::move(replacement), fallbackPipeline);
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
            const auto& counts = native->viewportFrames->assignmentCounts;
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
            const auto& counts = native->viewportFrames->drawCounts;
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

    // The viewport's own body shader must receive the same unit-albedo light
    // as a material plugin. Offscreen, projected, edge and FX draws keep their
    // own shaders and descriptor tables.
    D3D12_GPU_DESCRIPTOR_HANDLE StockLightingInputs(Frame& frame, unsigned slot) {
        ScriptInputs inputs{};
        const auto read = [&](unsigned index, const char* name, DXGI_FORMAT format) {
            MmsDx12FrameLayerV1 layer{};
            if (plugins::QueryDx12FrameLayer(name, layer) != MMS_OK || !layer.color ||
                layer.width != width || layer.height != height || layer.colorFormat != format ||
                !(layer.colorState & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) ||
                !(layer.flags & MMS_DX12_LAYER_FLAG_LINEAR_COLOR) ||
                (layer.flags & MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE)) return false;
            const auto desc = layer.color->GetDesc();
            if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1 ||
                desc.Width != width || desc.Height != height || desc.Format != format ||
                desc.SampleDesc.Count != 1 || (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) return false;
            inputs[index] = {layer.color, format, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
            return true;
        };
        constexpr auto hdr = DXGI_FORMAT_R16G16B16A16_FLOAT;
        // Root table 7 starts at t7. The native shader uses t8 through t11.
        if (!read(1, "dxr.visibility", DXGI_FORMAT_R32G32B32A32_FLOAT) ||
            !read(2, "dxr.indirect", hdr)) return {};
        read(3, "dxr.lights", hdr);
        read(4, "dxr.sun", hdr);
        return ScriptInputTable(frame, slot, inputs);
    }

    ID3D12PipelineState* StockLightingPipeline(ID3D12PipelineState* base,
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, bool redirected) {
        // Stock PSOs are owned for the device lifetime, including the
        // redirected MRT and stencil variants.
        auto& pipeline = lightingPipelines[base];
        if (pipeline) return pipeline.Get();
        auto& ps = lightingPixelShader[redirected];
        if (!ps) {
            const auto source = std::string("#define MMS_STOCK_LIGHTING 1\n") + kNativeShader;
            ps = Compile(source.c_str(), redirected ? "psColor" : "ps", "ps_5_1");
        }
        auto stock = desc;
        stock.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        if (redirected) {
            stock.BlendState.IndependentBlendEnable = TRUE;
            for (unsigned i = 1; i < stock.NumRenderTargets; ++i)
                stock.BlendState.RenderTarget[i].RenderTargetWriteMask = 0;
        }
        Check12(Device()->CreateGraphicsPipelineState(&stock, IID_PPV_ARGS(&pipeline)), "native lighting PSO");
        return pipeline.Get();
    }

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
        // Keep the full shader signatures in the descriptor exposed to
        // material selectors. Only the native single-target PSO is narrower.
        if (stock.NumRenderTargets == 1) {
            if (!projectedVertexShader) projectedVertexShader = Compile(kNativeShader, "projectedVS", "vs_5_1");
            if (!projectedPixelShader) projectedPixelShader = Compile(kNativeShader, "projectedPS", "ps_5_1");
            stock.VS = {projectedVertexShader->GetBufferPointer(), projectedVertexShader->GetBufferSize()};
            stock.PS = {projectedPixelShader->GetBufferPointer(), projectedPixelShader->GetBufferSize()};
        }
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
        if (!f.indices || !skinnedVertices || draws.empty() || ctx.skinnedVertexCount == 0) return false;
        try {
            ComPtr<ID3D12Device5> dxrDevice;
            ComPtr<ID3D12GraphicsCommandList4> dxrCmd;
            if (FAILED(Device()->QueryInterface(IID_PPV_ARGS(&dxrDevice))) ||
                FAILED(ctx.commands->QueryInterface(IID_PPV_ARGS(&dxrCmd)))) return false;

            std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms;
            // A postprocess-only frame has no viewport material snapshot.
            // Use this frame's draw ranges, in the same order as the viewport.
            geoms.reserve(draws.size());
            const auto vertexBase = skinnedVertices->GetGPUVirtualAddress();
            const auto indexBase = f.indices->GetGPUVirtualAddress();
            for (const auto& draw : draws) {
                if (draw.carrierOnly || draw.count < 3) continue;
                D3D12_RAYTRACING_GEOMETRY_DESC g{};
                g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                g.Flags = draw.diffuseAlpha
                    ? D3D12_RAYTRACING_GEOMETRY_FLAG_NONE
                    : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                g.Triangles.VertexBuffer.StartAddress = vertexBase;
                g.Triangles.VertexBuffer.StrideInBytes = sizeof(gpu::Output);
                g.Triangles.VertexCount = ctx.skinnedVertexCount;
                g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                g.Triangles.IndexBuffer = indexBase + UINT64(draw.first) * sizeof(uint32_t);
                g.Triangles.IndexCount = draw.count;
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
            if (!self.environment.gravityValid) return MMS_E_FAILED;
            *static_cast<MmsDx12FrameGravityDataV1*>(outStruct) = self.environment.gravity;
            return MMS_OK;
        }

        if (std::strcmp(dataId, MMS_DX12_FRAME_DATA_TEMPORAL) == 0) {
            if (probe) return MMS_OK;
            if (const MmsResult vr = validateHeader(sizeof(MmsDx12FrameTemporalDataV1)); vr != MMS_OK) return vr;
            auto& out = *static_cast<MmsDx12FrameTemporalDataV1*>(outStruct);
            out = {};
            out.h = {sizeof(out), 1, 0};
            const auto& aa = self.aaFrames[slot];
            const bool hasPrev = self.aaSamples > 0 && self.aaLastSlot != slot;
            const unsigned prevSlot = hasPrev ? self.aaLastSlot : slot;
            const auto& prevAa = self.aaFrames[prevSlot];
            const auto& prevFrame = self.frames[prevSlot];
            if (!hasPrev) out.flags |= MMS_DX12_FRAME_TEMPORAL_DISCONTINUITY;
            if (ctx.motionReady && self.aaEnabled && aa.motion) {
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
                ID3D12Resource* histDepth = prevFrame.resolvedDepth && prevFrame.resolvedDepthSerial == prevFrame.renderSerial
                    ? prevFrame.resolvedDepth.Get() : prevFrame.depth.Get();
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
            const auto& frame = self.frames[slot];
            if (frame.shadowFitted) {
                out.flags |= MMS_DX12_FRAME_SHADOW_MATRIX;
                std::copy_n(frame.fittedShadowMatrix.data(), 16, out.shadowViewProjection);
            }
            if (frame.sampledShadow) {
                const auto desc = frame.sampledShadow->GetDesc();
                out.flags |= MMS_DX12_FRAME_SHADOW_SELF_MAP;
                out.selfShadowMap = frame.sampledShadow;
                out.shadowMapFormat = desc.Format;
                out.shadowMapState = shadowRead;
                out.shadowWidth = static_cast<uint32_t>(desc.Width);
                out.shadowHeight = desc.Height;
            }
            if (self.environment.groundEnabled) {
                out.flags |= MMS_DX12_FRAME_SHADOW_GROUND;
                const auto& mat = self.environment.projected;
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
        scene.color = frame.color.Get();
        viewportFrames->Describe(scene);
        scene.lifetime = &frame; scene.retain = Frame::Retain;
        std::memcpy(scene.worldViewProjection, &wvp, sizeof(scene.worldViewProjection));
        std::memcpy(scene.world, world, sizeof(scene.world));
        std::memcpy(scene.view, &view, sizeof(scene.view));
        std::memcpy(scene.projection, &projection, sizeof(scene.projection));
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

#include "d3d12_native_views.inc"
    bool Render(MMDApp* app, const FrameCameraMatrices& camera, const VideoSampleInput* video = nullptr,
                bool nonblocking = false, SceneViews* views = nullptr) {
        const auto* world = camera.world;
        // A failed mesh capture or export can leave this renderer allocated.
        using Stage = frame_rate::audit::NativeStages;
        auto* audit = !video && app->PlaybackActive() ? frame_rate::audit::BeginNative() : nullptr;
        auto* detail = audit ? frame_rate::audit::State().stages.Begin() : nullptr;
        using DispatchLog = frame_rate::audit::PlaybackDispatchLog;
        auto* schedule = audit ? &frame_rate::audit::State().scheduling : nullptr;
        if (needsDrain) WaitAll();
        if (detail) detail->Mark(Stage::Drained);
        const bool prepareOnWorker = nonblocking && !LegacyMmeLoaded();
        const bool holdPlayback = prepareOnWorker && ViewportPlaybackSample::CanHold(*app);
        const auto wake = holdPlayback ? updates::PlaybackViewportWake(app) : updates::ViewportWorkWake{};
        preparationWorker.SetCompletion(wake.window ? std::function<void()>([wake] { wake.Post(); }) : nullptr);
        const bool paused = !app->PlaybackActive();
        const bool cacheBones = prepareOnWorker && !app->state.depthDeviceEnabled;
        const bool viewportPass = video ? videoViewportPass : plugins::HasDx12ViewportPass();
        const bool layerProducers = plugins::HasDx12LayerProducers();
        plugins::ClearDx12FrameLayers();
        const bool selectMaterial = plugins::HasDx12MaterialSelectors();
        frameSamplers.clear();
        samplerSnapshot = {};
        const bool readObjects = viewportPass || layerProducers || selectMaterial || views;
        if (detail) detail->Mark(Stage::Setup);
        if (readObjects) samplerSnapshot = CaptureNativeSamplerState(app->Renderer()->device);
        if (detail) detail->Mark(Stage::Samplers);
        const auto sampleTime = ViewportFrameTime::Sample(*app, video ? &video->timelineSeconds : nullptr);
        const double cacheSeconds = sampleTime.seconds;
        const bool gpuDeformers = plugins::HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN);
        const bool postprocess = plugins::HasDx12Postprocess(video ? video->mode : 0);
        frameLight = app->SceneLight();
        environment.Capture(*app, viewportPass || layerProducers || gpuDeformers || postprocess);
        if (readObjects) ReadViewportObjects(*app, sampleTime);
        else viewportFrames.Reset();
        const bool profileCarriers = schedule && schedule->Detailed() && viewportPass;
        if (profileCarriers) schedule->Begin(DispatchLog::Carriers);
        if (detail) detail->Mark(Stage::Objects);
        const auto carriers = viewportPass ? ReadCarrierSlots() : CarrierSlots{};
        if (detail) detail->Mark(Stage::Carriers);
        if (profileCarriers) schedule->End(DispatchLog::Carriers);
        auto* recycle = detail ? frame_rate::audit::State().stages.PendingRecycle() : nullptr;
        const auto indexSources = ModelIndexSources(*app, carriers);
        if (recycle) recycle->indexSources.Mark();
        const ViewportIndexPreparation::Topology* topology = nullptr;
        const bool indicesReady = !nonblocking || indexPreparation.Poll(
            indexSources, topology, recycle ? &recycle->skippedIndexBytes : nullptr);
        if (detail) detail->Mark(Stage::Indices);
        if (recycle && topology) {
            recycle->topologyRevision = topology->revision;
            recycle->modelIndexBytes = topology->indices.size() * sizeof(unsigned);
        }
        auto scene = DescribeGeometry(app, carriers, cacheSeconds);
        if (detail) detail->Mark(Stage::Described);
        const bool rebuildGeometry = !geometryValid || scene.simulated || scene.stamp != geometryStamp ||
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
        const bool ready = indicesReady && verticesReady;
        pendingPlaybackSample = holdPlayback && !ready ? ViewportPlaybackSample::Capture(*app)
                                                       : ViewportPlaybackSample{};
        if (detail) detail->Mark(Stage::Prepared);
        if (!ready) {
            if (prepareOnWorker && paused && !geometryRevision) PrepareLoadingMips(*app, indexSources);
            if (detail) frame_rate::audit::State().stages.Retry(false, audit->start, detail->stamps[Stage::Prepared].qpc);
            return false;
        }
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
        if (detail) detail->Mark(Stage::Resized);
        const bool editing = !video && !app->PlaybackActive();
        const float timeline = static_cast<float>(cacheSeconds);
        const auto now = MmeEffectClock::Clock::now();
        const auto& snapshot = video ? HostMmeOutputEffectClock().Sample(now, timeline, video->outputFrame)
            : HostMmeEffectClock().SampleFrame(now, timeline, editing);
        std::copy(snapshot.begin(), snapshot.end(), effectClocks.values);
        const auto videoInfo = video ? MmsDx12VideoSampleInfoV1{uint64_t(video->outputFrame) + 1,
            video->outputFrame, video->sampleIndex, video->timelineFrame, video->timelineSeconds}
            : MmsDx12VideoSampleInfoV1{};
        const auto* sampleInfo = video ? &videoInfo : nullptr;
        if (detail) detail->Mark(Stage::BeforeIndex);
        // Wait only for in-flight Present() before querying the next backbuffer
        // index so swap->GetCurrentBackBufferIndex() never races Present().
        submitWorker.WaitPresent();
        if (asyncNeedsDrain.exchange(false)) needsDrain = true;
        const unsigned slot=video ? (lastSlot + 1) % unsigned(frames.size()) : swap->GetCurrentBackBufferIndex();
        auto& f=frames[slot];
        if (detail) detail->Mark(Stage::Slot);
        if (audit) QueryPerformanceCounter(&audit->wait);
        submitWorker.WaitSlot(slot);
        Wait(f.done);
        if (audit) QueryPerformanceCounter(&audit->ready);
        if (detail) detail->Mark(Stage::Ready);
        using Recycle = frame_rate::audit::NativeStageLog::Recycle;
        if (recycle) {
            // A rejected or occluded Present need not advance the back buffer.
            recycle->slot = slot;
            recycle->previousSerial = f.renderSerial;
            recycle->uploads = unsigned(f.uploads.size());
            recycle->retained = unsigned(f.retained.size());
            recycle->pipelines = unsigned(f.materialPipelines.size());
            recycle->mipPages = unsigned(f.assetMipPages.size());
            recycle->mipViews = unsigned(f.scriptMipViews.size());
        }
        f.uploads.clear();
        if (recycle) recycle->Mark(Recycle::Uploaded);
        if (audit) QueryPerformanceCounter(&frame_rate::audit::State().pending.timing);
        PublishFrameTiming(f);
        if (audit) QueryPerformanceCounter(&frame_rate::audit::State().pending.reported);
        if (recycle) recycle->Mark(Recycle::Published);
        f.ClearRetained();
        if (recycle) recycle->Mark(Recycle::Cleared);
        f.renderSerial = ++renderSerial;
        struct ClearFrameQueries {
            FrameDataContext& context;
            ~ClearFrameQueries() { context = {}; }
        } clearQueries{frameDataContexts[slot]};
        f.auditRow = SIZE_MAX;
        const bool captureMesh = meshCapture.active && !video;
        meshCaptureFrame = {};
        if (recycle) recycle->Mark(Recycle::Mesh);
        Check12(f.allocator->Reset(),"native allocator reset");
        if (recycle) recycle->Mark(Recycle::Allocator);
        Check12(f.list->Reset(f.allocator.Get(),nullptr),"native list reset");
        if (detail) detail->Mark(Stage::Reset);
        struct CaptureListCleanup {
            Frame& frame;
            ID3D12GraphicsCommandList* openList = nullptr;
            bool submitted = false;
            ~CaptureListCleanup() {
                if (openList) openList->Close();
                if (!submitted) frame.DiscardPluginViews(0);
                if (frame.assetListOpen && frame.assetList) {
                    frame.assetList->Close();
                    frame.assetListOpen = false;
                }
            }
        } captureCleanup{f, f.list.Get()};
        plugins::Dx12ReadbackHost::Frame readback(Device(), skin.Queue(), generation, f.renderSerial, f.list.Get(), f.allocator.Get());
        if (recycle) recycle->Mark(Recycle::Readback);
        const bool timed = !video && StartFrameTiming(f);
        if (recycle) recycle->Mark(Recycle::Timing);
        const UINT timingStride = timed ? FrameTimestampCount() : 0;
        const UINT timingCount = std::min(timingStride, sceneTicks);
        const UINT timingIndex = timed ? slot * (timingStride + readbackTicks) : 0;
        // Gather can already record uploads. Only resolve this marker if
        // geometry actually leaves the queue separately from the final list.
        if (timed) f.list->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + timingStride);
        auto* commands = detail && timingCount == sceneTicks ?
            frame_rate::audit::State().stages.PendingCommands() : nullptr;
        const auto stage=[&](ID3D12GraphicsCommandList* list,UINT index) {
            if (timingCount < detailedTicks) return;
            list->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex+index);
            // The command recording and GPU execution boundaries share the
            // mode-3 query order. The final HUD interval ends at queue submit.
            static_assert(std::size(frame_rate::audit::NativeStageLog::commands) == sceneTicks - 4);
            if (commands) (*commands)[index - 3].Mark();
        };
        const auto sceneStage=[&](SceneTick index) {
            if (timingCount==sceneTicks) stage(f.list.Get(), index);
        };
        if (accessoryScreen) {
            const auto desc = accessoryScreen->GetDesc();
            if (desc.Width != width || desc.Height != height) accessoryScreen.Reset();
        }
        accessoryUsesScreen = false;
        if (recycle) recycle->Mark(Recycle::Gather);
        if (audit) QueryPerformanceCounter(&audit->gather);
        const auto modelIndexCount = Gather(app,world,f,slot,cacheBones,recycle,indexSources,topology,carriers,
                                            scene,rebuildGeometry,preparedVertices,cacheSeconds,gpuDeformers,views != nullptr);
        if (audit) QueryPerformanceCounter(&audit->gathered);
        if (detail) detail->Mark(Stage::Gathered);
        indexRevision = indexHistory.Finish(indices, modelIndexCount);
        bool recordedDeformation = false;
        // Offline accumulation is owned by the viewport pass. Editor TAA
        // would feed earlier output frames back into its finished image.
        if (!video) AaPrepare(app,f);
        f.hudAtlasBytes = {};
        const auto fontUpload = video ? scene_font::UploadStamp{} : PrepareHud(app,f,slot,world);
        if (video) {
            const bool hasPic = app->PictureBackgroundEnabled() && app->PictureBackgroundTexture();
            const bool hasVid = app->AviBackgroundEnabled() == 1 && app->AviBackgroundSurface();
            if (hasPic || hasVid || BackgroundVisible()) {
                InitializeHud();
                const auto* wr = app->Renderer();
                const LONG bw = wr && !wr->multisampleAvailable && wr->screenWidth > 0 ? wr->screenWidth : app->state.renderW;
                const LONG bh = wr && !wr->multisampleAvailable && wr->screenHeight > 0 ? wr->screenHeight : app->state.renderH;
                windowScene = {0, 0, (std::max)(1L, bw), (std::max)(1L, bh)};
                std::vector<HudVertex> bgVertices;
                PrepareBackground(*app, f, slot, bgVertices);
                if (!bgVertices.empty())
                    Upload(hudFrames[slot].vertices, bgVertices.data(), bgVertices.size() * sizeof(HudVertex));
            }
        }
        const bool accessoriesChanged = !video && (aaEnabled || viewportPass || layerProducers) &&
            UpdateAccessoryState(*app);
        const bool outlines = std::any_of(draws.begin(), draws.end(), [](const Draw& draw) { return draw.edge && !draw.carrierOnly; });
        const auto frameDelta=std::int64_t(sampleTime.frame)-aaTime.frame;
        if(aaSamples&&(aaLastSlot==slot || sampleTime.ResetsPhysics(aaTime) || (frameDelta>8&&!sampleTime.advancing) ||
            aaIndexRevision!=indexRevision || aaBackground!=(app->state.blackBackgroundEnabled!=0) ||
            aaWireframe!=(app->WireframeRenderingEnabled()!=0) || aaOutlines!=outlines ||
            accessoriesChanged))aaSamples=0;
        aaOutlines=outlines;
        const unsigned pipelineIndex=aaEnabled?4:sampleIndex;
        D3DMATRIX view{}, projection{}, wv{}, wvp{};
        std::memcpy(&view, camera.view, sizeof(view));
        std::memcpy(&projection, camera.projection, sizeof(projection));
        auto& api=d3dx::Get();api.Load();api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(&wv),reinterpret_cast<const d3dx::D3DXMATRIXF*>(world),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&view));
        api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(&wvp),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&wv),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&projection));
        gpu::Ticket ticket;const bool geometry=!packed.vertices.empty()&&!indices.empty();
        std::optional<dx12_detail::ViewportMeshLease> mesh;
        const auto meshSource = [&] {
            return dx12_detail::ViewportMeshSource{generation, f.renderSerial, app->SceneGeneration(),
                app->SceneRevision(), geometryRevision, indexRevision, textureCacheRevision, skin.OutputAllocation(ticket),
                slot, ticket, skin.OutputResource(ticket), f.sourceIndices.Get(), indices.size()};
        };
        dx12_detail::IndexBufferContent recordedIndices;
        f.geometrySource = 0;
        const auto precision = captureMesh ? TransparentSortPrecision::Off :
            static_cast<const MMDApp&>(*app).TransparentMaterialSortPrecision();
        const bool sorting = precision != TransparentSortPrecision::Off;
        const bool crossObjects = sorting && app->TransparentSortCrossObjects();
        if (precision != alphaOrder.precision || crossObjects != alphaOrder.cross) aaSamples = 0;
        const auto mergeFaces = PrepareAlphaOrder(precision, crossObjects, wv, views != nullptr);
        const auto projected = GroundProjection(view);
        const bool selfShadow=(app->PlaybackActive() || app->UsesViewportTool()) &&
            app->state.selfShadowEnabled && app->SelfShadowMode()>0;
        const bool shadowGeometry = geometry && selfShadow && hasShadowGeometry;
        bool postSkinBounds = false;
        if (views) {
            try {
                ArrangeViewSlots(f, *views);
                views->accessorySplit = app->AccessoryRenderSplitOrder();
                if (!geometry || !projected)
                    for (auto& cameraView : views->cameras) cameraView.groundShadow = false;
                if (shadowGeometry &&
                    std::any_of(views->cameras.begin(), views->cameras.end(),
                                [](const auto& v) { return v.selfShadow; }))
                    views->shadowSize = std::clamp(app->ShadowResolutionLimit(), 512u, 8192u);
                views->unsupportedSamples = std::any_of(views->cameras.begin(), views->cameras.end(),
                    [&](const auto& view) { return !ViewSamplesSupported(view); });
                views->admitted = !views->unsupportedSamples &&
                    ViewMemoryAvailable(f.views.data(), slot, *views, geometry, outlines, sorting, mergeFaces) &&
                    (!mergeFaces || PrepareViewAlpha(f, mergeFaces));
            } catch (const std::bad_alloc&) {
                views->admitted = false;
            }
            if (!views->admitted) f.views.clear();
        }
        if (audit) QueryPerformanceCounter(&audit->skin);
        if(geometry){if(!skin.Submit(packed.vertices,packed.bones,packed.materials,packed.parameters,ticket,
            timed ? timestampHeap.Get() : nullptr, timingIndex, &vertexHistory.Blocks(),
            timingStride == skinTicks ? timingIndex + sceneTicks : ~0u))throw std::runtime_error(skin.Error());
            if (schedule) schedule->Begin(DispatchLog::Geometry);
            const bool split = schedule && schedule->Detailed();
            if (audit) QueryPerformanceCounter(&audit->skinned);
            if (detail) detail->Mark(Stage::Skinned);
            f.geometrySource = skin.InputResource(ticket)->GetGPUVirtualAddress();
            // Only an actual sort overwrites the destination. An enabled sort
            // setting on an opaque scene can reuse the frame slot's clean copy.
            const unsigned sortCapacity = sorting ? std::max(mergeFaces ? 1u : 0u, TransparentSortCapacity()) : 0;
            const dx12_detail::IndexBufferContent authored{indexRevision, indexHistory.ModelIndexRevision()};
            const auto bytes = indices.size() * sizeof(indices.front());
            const auto firstByte = [&](const dx12_detail::IndexBufferContent& saved) {
                return saved.FirstChanged(authored, modelIndexCount, indices.size()) * sizeof(indices.front());
            };
            if (recycle) recycle->indexBytes = bytes;
            if (f.uploadedIndices.stream != indexRevision) {
                if (Buffer(f.sourceIndices, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ))
                    f.uploadedIndices = {};
                const auto first = firstByte(f.uploadedIndices);
                WriteUpload(f.sourceIndices.Get(), indices.data(), first, bytes);
                if (recycle) recycle->indexUploadBytes = bytes - first;
            }
            f.uploadedIndices = authored;
            if (Buffer(f.indices, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) {
                f.indicesReady = false;
                f.syncedIndices = {};
            }
            auto indexState = f.indicesReady ? kSceneIndices : D3D12_RESOURCE_STATE_COPY_DEST;
            const auto transitionIndices = [&](D3D12_RESOURCE_STATES next) {
                if (indexState == next) return;
                auto barrier = Barrier(f.indices.Get(), indexState, next);
                f.list->ResourceBarrier(1, &barrier);
                indexState = next;
            };
            const auto first = firstByte(f.syncedIndices);
            if (first < bytes) {
                transitionIndices(D3D12_RESOURCE_STATE_COPY_DEST);
                f.list->CopyBufferRegion(f.indices.Get(), first, f.sourceIndices.Get(), first, bytes - first);
                if (recycle) recycle->indexCopyBytes = bytes - first;
            }
            if (!deformerRanges.empty()) {
                if (split) schedule->Next(DispatchLog::Bindings);
                // Topology consumers need authored indices, independent of the view.
                transitionIndices(kSceneIndices);
                auto* deformVertices = skin.OutputResource(ticket);
                if (deformVertices && ticket.count) {
                    const bool discontinuity = !lastDeformation || !sampleTime.ContinuousDeformation(*lastDeformation);
                    const double dt = discontinuity ? 0.0 : cacheSeconds - lastDeformation->seconds;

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
                    gpuDeform.timelineFrame = sampleTime.frame;
                    gpuDeform.flags = discontinuity ? MMS_DX12_DEFORMER_DISCONTINUITY : 0u;
                    gpuDeform.timeSeconds = cacheSeconds;
                    gpuDeform.deltaSeconds = dt;
                    gpuDeform.ranges = deformerRanges.data();
                    gpuDeform.retainContext = &f;
                    gpuDeform.retainResource = Frame::Retain;
                    // The chain is still writing the UAV. Report DXR capability,
                    // but only downstream passes may build from the final geometry.
                    frameDataContexts[slot] = {this, app, slot};
                    gpuDeform.dataContext = &frameDataContexts[slot];
                    gpuDeform.queryData = [](void* ctx, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
                        if (!ctx || !dataId.data || !dataId.bytes || dataId.bytes >= 256u) return MMS_E_ARGUMENT;
                        const auto* context = static_cast<const FrameDataContext*>(ctx);
                        if (!context->owner || context->owner->activeDeformer != context) return MMS_E_NOT_READY;
                        constexpr char constants[] = MMS_DX12_DEFORMER_DATA_CONSTANTS;
                        if (dataId.bytes == sizeof(constants) - 1 &&
                            !std::memcmp(dataId.data, constants, sizeof(constants) - 1))
                            return context->owner->QueryDeformerConstants(*context, outStruct, outSize);
                        constexpr char skinning[] = MMS_DX12_DEFORMER_DATA_SKINNING;
                        if (dataId.bytes == sizeof(skinning) - 1 &&
                            !std::memcmp(dataId.data, skinning, sizeof(skinning) - 1))
                            return context->owner->QueryDeformerSkinning(*context, outStruct, outSize);
                        constexpr char materials[] = MMS_DX12_DEFORMER_DATA_MATERIALS;
                        if (dataId.bytes == sizeof(materials) - 1 &&
                            !std::memcmp(dataId.data, materials, sizeof(materials) - 1))
                            return context->owner->QueryDeformerMaterials(outStruct, outSize);
                        if (std::memchr(dataId.data, 0, static_cast<size_t>(dataId.bytes))) return MMS_E_ARGUMENT;
                        char idBuf[256];
                        std::memcpy(idBuf, dataId.data, static_cast<size_t>(dataId.bytes));
                        idBuf[dataId.bytes] = '\0';
                        return QueryFrameData(ctx, idBuf, outStruct, outSize);
                    };
                    deformerTicket = ticket;
                    activeDeformer = &frameDataContexts[slot];
                    if (split) schedule->Next(DispatchLog::Deformers);
                    const auto result = plugins::EvaluateGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN, gpuDeform);
                    if (split) schedule->Next(DispatchLog::Restore);
                    activeDeformer = nullptr;
                    deformerTicket = {};
                    // Earlier callbacks may already have written the UAV. Discard
                    // the list before sorting or publishing any of its geometry.
                    if (result != MMS_OK) {
                        Check12(Device()->GetDeviceRemovedReason(), "native deformer device removed");
                        throw DeformerFailure(result);
                    }

                    auto toSrv = Barrier(deformVertices, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    f.list->ResourceBarrier(1, &toSrv);
                    recordedDeformation = true;
                }
            }
            // The upload buffer retains author order even when a camera sorts
            // its own index buffer. Never publish a partially deformed stream.
            mesh.emplace(meshSource(), viewportFrames.Borrow());
            // Generate depth keys from the positions left by the full post-skin chain.
            if (sortCapacity) {
                if (split) schedule->Next(DispatchLog::Sort);
                transitionIndices(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                SortTransparent(f.list.Get(), mesh->Read(meshSource()), f.sortKeys, f.indices.Get(),
                                wv, sortCapacity, mergeFaces);
            }
            if (split) schedule->Next(DispatchLog::Finalize);
            transitionIndices(kSceneIndices);
            auto* sortViews = views && views->admitted ? views : nullptr;
            if (mergeFaces) RecordAlphaReadback(f, sortCapacity, mergeFaces, sortViews, mesh->Read(meshSource()));
            postSkinBounds = recordedDeformation && shadowGeometry && !shadowModelRanges.empty();
            if (postSkinBounds) {
                // The deformer has only been recorded so far. Dispatch bounds
                // after its UAV barrier on this list, never ahead of it.
                InitializeShadow();
                PrepareShadowBoundsBuffers(modelBounds.postSkin);
                RecordShadowBounds(f.list.Get(), modelBounds.postSkin, ticket);
            }
            if (mergeFaces || postSkinBounds) {
                // Depth keys and exact deformed bounds share one fence wait.
                if (timed) f.list->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + timingStride + 1);
                Check12(f.list->Close(), "close geometry readback");
                captureCleanup.openList = nullptr;
                ID3D12CommandList* list = f.list.Get();
                skin.Queue()->ExecuteCommandLists(1, &list);
                // A later viewport callback can fail after this list has already
                // advanced the solver. Retrying that timestamp must get zero dt.
                if (recordedDeformation) lastDeformation = sampleTime;
                f.indicesReady = true;
                f.syncedIndices = {};
                Check12(SignalNext(), "signal geometry readback");
                f.done = sequence;
                LARGE_INTEGER begin{}, end{};
                if (timed) QueryPerformanceCounter(&begin);
                Wait(f.done);
                if (timed) {
                    QueryPerformanceCounter(&end);
                    f.timedReadback = true;
                    f.geometryWaitTicks = end.QuadPart - begin.QuadPart;
                }
                Check12(f.list->Reset(f.allocator.Get(), nullptr), "resume after geometry readback");
                captureCleanup.openList = f.list.Get();
                if (mergeFaces) FinishAlphaOrder(f, mergeFaces, sortViews);
            }
            if (!sortCapacity) recordedIndices = authored;
        }
        stage(f.list.Get(),3); // Asset uploads, index preparation, GPU deformers and sorting.
        if (schedule) {
            schedule->End(DispatchLog::Geometry);
            schedule->Begin(DispatchLog::Shadow);
        }
        PrepareShadowCoverage(*app, f, slot, ticket, shadowGeometry, !video && app->PlaybackActive(),
            world, view, projection, views && views->admitted ? views : nullptr, postSkinBounds);
        if (projected) {
            const auto& white = SceneTexture(nullptr, f);
            for (unsigned i = 0; i < 3; ++i)
                WriteTextureView(ProjectedTextureStart + slot * 3 + i, white.gpu.Get(), white.format, white.levels);
        }
        const int shadowMode=selfShadow?app->SelfShadowMode():0;
        const unsigned shadowResolutionLimit=selfShadow?app->ShadowResolutionLimit():0u;
        const float shadowDistance=selfShadow?app->ShadowDistance():-1.f;
        const bool adaptiveShadow=selfShadow && app->AdaptiveShadowResolution();
        if(lastShadowMode!=shadowMode || lastShadowResolutionLimit!=shadowResolutionLimit ||
           lastShadowDistance!=shadowDistance ||
           lastAdaptiveShadow!=adaptiveShadow){
            aaSamples=0;
            viewportScene.valid = false;
            lastShadowMode=shadowMode;
            lastShadowResolutionLimit=shadowResolutionLimit;
            lastShadowDistance=shadowDistance;
            lastAdaptiveShadow=adaptiveShadow;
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
        if (viewportPass || layerProducers) {
            if (mesh) DescribeViewportMaterials(*mesh->Objects(), spareDrawTable);
            else spareDrawTable.Prepare(0);
        }
        // These stages can write to the shared scene and asset lists. Abort
        // the export before either list submits, even if the final recorder
        // could still succeed. NOT_FOUND explicitly skips an optional stage.
        const auto checkExportStage = [&](MmsResult result, const char* phase) {
            Check12(Device()->GetDeviceRemovedReason(), "native export device removed during viewport preparation");
            if (result != MMS_OK && result != MMS_E_NOT_FOUND)
                throw std::runtime_error(std::string("DX12 export viewport ") + phase + " failed: " +
                                         std::to_string(result));
        };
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
            const auto result = plugins::PrepareDx12ViewportFrame(prepare, effectClocks, &targets, sampleInfo);
            pluginUsed |= result == MMS_OK;
            if (video) checkExportStage(result, "frame prepare");
        }
        PrepareShadow(*app, f, slot, ticket, shadowGeometry,
            world, view, projection, wvp, wv);
        stage(f.list.Get(),4);
        if (schedule) schedule->End(DispatchLog::Shadow);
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
        }
        SceneTargetSelection sceneSelection{Device(),
            {nullptr, nullptr, viewportRtv, DXGI_FORMAT_B8G8R8A8_UNORM, width, height, {1, 0}},
            {nullptr, nullptr, dsv, DXGI_FORMAT_D32_FLOAT, width, height, {1, 0}}};
        unsigned sceneTransitions = 0;
        std::array<D3D12_RESOURCE_BARRIER, 4> sceneBarriers{};
        auto* preprocessDepth = f.depth.Get();
        std::optional<dx12_detail::ViewportDrawFrame> viewDraws;
        const auto bindViewRecorder = [&](MmsDx12ViewportFrameV1& frame, OffscreenReplay& context) {
            if (mesh) context.viewMesh = &mesh->Read(meshSource());
            frame.offscreen = &context;
            frame.recordOffscreen = RecordOffscreen;
            frame.recordSceneView = RecordPluginView;
        };
        const auto bindViewportMesh = [&](MmsDx12ViewportFrameV1& viewport) {
            if (!mesh) return;
            viewDraws->Describe(viewport, mesh->Read(meshSource()), f.indices.Get());
            frameDataContexts[slot].skinnedVertices = viewport.vertices;
            frameDataContexts[slot].skinnedVertexCount = viewport.vertexCount;
        };
        if (viewportPass || layerProducers) {
            viewDraws.emplace(spareDrawTable, geometry ? f.indices.Get() : nullptr);
            if (sampleIndex) {
                sceneSelection.baseDepth.view = SingleSampleDepthView(f, slot);
                preprocessDepth = f.resolvedDepth.Get();
                f.list->ClearDepthStencilView(sceneSelection.baseDepth.view, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
                f.list->ClearRenderTargetView(viewportRtv, clear, 0, nullptr);
            }
        }
        // Bracket optional producer commands on lists that always submit,
        // including when a producer discards its own command list.
        sceneStage(TargetsReady);
        auto& lists = f.submission;
        lists.clear();
        lists.reserve(8);
        bool layerListRecorded = false;
        uint32_t layerRequestNextFrame = 0;
        uint64_t layerSceneRevision = 0;
        if (layerProducers) {
            // One allocator, one open list. Keep uploads and deformation even if a producer fails.
            Check12(f.list->Close(), "native layer preparation close");
            captureCleanup.openList = nullptr;
            lists.push_back(f.list.Get());
            MmsDx12ViewportFrameV1 layerFrame{};
            DescribeViewportSnapshot(layerFrame, *app, f, slot, world, view, projection, wvp, sampleInfo);
            layerFrame.depth = preprocessDepth;
            layerFrame.colorRtv = viewportRtv;
            bindViewportMesh(layerFrame);
            // Scene queries use the same scoped context as the main viewport.
            // Layer producers can read animated lights before geometry is drawn.
            OffscreenReplay layerContext{*this, *app, f, layerFrame.vertices, slot, &layerFrame,
                &wvp, &wv, selfShadow, projected ? &*projected : nullptr, true};
            layerContext.radiance = true;
            bindViewRecorder(layerFrame, layerContext);
            std::memcpy(layerFrame.unjitteredWorldViewProjection, &motionWvp, sizeof(motionWvp));
            if (!sampleInfo) {
                layerFrame.sceneRevision = ViewportSceneRevision(layerFrame, viewDraws->Table(), sampleTime.frame,
                                                                 sorting, sampleTime.advancing || captureEnabled);
            }
            layerSceneRevision = layerFrame.sceneRevision;
            layerFrame.requestNextFrame = &layerRequestNextFrame;
            const auto layerStyles = viewDraws->Table().Styles();
            const auto layerShadows = viewDraws->Table().Shadows();
            PluginRecording recording{*this, f, viewportRtv, slot, &layerFrame};
            pluginUsed = true;
            const auto layerResult = plugins::RecordDx12LayerProducers(
                layerFrame, effectClocks, layerStyles, layerShadows, sampleInfo,
                sampleInfo || !layerSceneRevision ? layerSceneRevision : viewportScene.radianceRevision,
                {&recording, PluginRecording::Begin, PluginRecording::Finish});
            Check12(Device()->GetDeviceRemovedReason(), "native layer producer device removed");
            layerListRecorded = layerResult == MMS_OK;
            if (!layerListRecorded) {
                plugins::ClearDx12FrameLayers();
                if (video && layerResult != MMS_E_NOT_FOUND)
                    throw std::runtime_error("DX12 export layer producer failed: " + std::to_string(layerResult));
            }
            OpenList(f, f.beforeLayers);
            f.list.Swap(f.beforeLayers);
            captureCleanup.openList = f.list.Get();
        }
        sceneStage(LayersDone);
        if (aaEnabled) {
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[]{rtv, motionRtv, outlineRtv};
            f.list->OMSetRenderTargets(3, targets, FALSE, &dsv);
        } else f.list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        D3D12_VIEWPORT vp{0,0,float(width),float(height),0,1};D3D12_RECT rect{0,0,LONG(width),LONG(height)};
        f.list->RSSetViewports(1,&vp);f.list->RSSetScissorRects(1,&rect);
        if (viewportPass) {
            MmsDx12ViewportFrameV1 preprocess{};
            DescribeViewportSnapshot(preprocess, *app, f, slot, world, view, projection, wvp, sampleInfo, f.list.Get());
            preprocess.commands = f.list.Get(); preprocess.depth = preprocessDepth; preprocess.colorRtv = viewportRtv;
            bindViewportMesh(preprocess);
            OffscreenReplay preprocessScene{*this, *app, f, preprocess.vertices, slot, &preprocess, &motionWvp, &wv, selfShadow,
                projected ? &*projected : nullptr, true};
            auto completedTurn = preprocessScene;
            completedTurn.beforeSceneGeometry = false;
            preprocessScene.afterNestedGeometry = &completedTurn;
            bindViewRecorder(preprocess, preprocessScene);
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
            // The integration entry point also returns NOT_READY when no
            // viewport recorder exists. Only a participating owner can fail.
            if (video && (result != MMS_E_NOT_READY || plugins::HasDx12ViewportPass()))
                checkExportStage(result, "preprocess");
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
        MmsDx12FrameLayerV1 beauty{};
        const bool pathBeauty = outlines && layerListRecorded &&
            plugins::QueryDx12FrameLayer("dxr.beauty", beauty) == MMS_OK &&
            (beauty.flags & MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE) && beauty.color && beauty.opacity > 0.f &&
            (beauty.blendMode == MMS_DX12_LAYER_BLEND_NORMAL || beauty.blendMode == MMS_DX12_LAYER_BLEND_DEPTH_COMPOSITE);
        const bool preserveOutline = pathBeauty ||
            (outlines && viewportPass && plugins::IsDx12PathTracingPreview(video != nullptr));
        MmsDx12GeometrySurfaceV1 pathOutline{};
        bool drawingPathOutline = false;
        if (!preserveOutline) {
            f.pathOutline.Reset();
            f.pathOutlineResolve.Reset();
        }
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
        // Preprocess may clear or redirect the scene. Draw on its primary
        // color only, before grid, shadows and geometry, leaving depth and
        // auxiliary targets (motion, outline and effect MRTs) untouched.
        if ((!alphaVideo && layerListRecorded) || (!alphaVideo && BackgroundVisible())) {
            const auto& target = sceneTargets.colors[0];
            const auto view = redirected ? target.view : rtv;
            const auto format = redirected ? target.format : DXGI_FORMAT_B8G8R8A8_UNORM;
            const auto samples = redirected ? target.samples : mainDepth.samples;
            const bool backdrop = !alphaVideo && layerListRecorded &&
                DrawSceneBackground(f.list.Get(), slot, view, format, samples);
            const bool media = !alphaVideo && BackgroundVisible();
            if (media) DrawBackground(f.list.Get(), slot, view, format, samples);
            if (backdrop || media) {
                if (redirected) BindSceneTargetViews(f.list.Get(), sceneTargets);
                else {
                    const D3D12_CPU_DESCRIPTOR_HANDLE colors[]{rtv, motionRtv, outlineRtv};
                    f.list->OMSetRenderTargets(aaEnabled ? 3 : 1, colors, FALSE, &mainDepth.view);
                }
            }
        }
        const auto drawGroundGrid = [&] {
            if (!app->GroundGridEnabled()) return;
            setStockViewport(true);
            auto* grid = redirected ? SceneGeometryPipeline(12, sceneTargets).pso.Get() :
                mainDepth.format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ?
                    MainStencilPipeline(static_cast<unsigned>(drawPipelines.size()) + pipelineIndex, mainDepth).pso.Get() :
                gridPso[pipelineIndex].Get();
            f.list->SetPipelineState(grid);
            f.list->SetGraphicsRootSignature(gridRoot.Get());
            f.list->SetGraphicsRootShaderResourceView(0,gridVertices->GetGPUVirtualAddress());
            f.list->SetGraphicsRoot32BitConstants(1,16,&wvp,0);
            f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
            f.list->DrawInstanced(static_cast<UINT>(kGroundGrid.size()),1,0,0);
        };
        sceneStage(PreprocessDone);
        if (!geometry) {
            sceneStage(ProjectedDone);
            drawGroundGrid();
            sceneStage(OpaqueDone);
            sceneStage(TransparentDone);
        }
        if (captureMesh) BeginMeshCaptureFrame(f.list.Get());
        if (geometry) {
            auto value = GeometryConstants(wvp, wv, world, &view._11, &projection._11,
                drawWidth, drawHeight, selfShadow);
            value.flags[2] = motionValid ? 1.f : 0.f;
            value.flags[3] = aaEnabled && !redirected ? 1.f : 0.f;
            std::memcpy(value.previousWvp, motionValid ? &previous.camera : &motionWvp, sizeof(motionWvp));
            std::memcpy(value.motionWvp, &motionWvp, sizeof(motionWvp));
            std::memcpy(value.previousWv, motionValid ? &previous.view : &wv, sizeof(wv));
            std::vector<size_t> solidOffsets;
            UploadGeometryConstants(f.constants, value, captureMesh ? nullptr : &solidOffsets);
            if (projected) UploadGroundConstants(f.projectedConstants, value, *projected);
            const auto bindGeometry = [&] {
                SetGeometryHeaps(f, f.list.Get());
                f.list->SetGraphicsRootSignature(drawRoot.Get());
                auto* vertices = mesh->Read(meshSource()).vertices;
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
                materialContext.objects->Describe(materialScene);
                materialScene.readObject = ReadViewportObject;
                materialScene.offscreen = &materialContext;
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
            const bool ordinaryMsaa = shadowDepth.resource && sampleIndex && !redirected && !mainStencil &&
                !captureMesh && !video;
            const auto depthPolicy = ordinaryMsaa ? ProjectedDepthPolicy() : ProjectedDepth::Separate;
            const bool shareScene = depthPolicy == ProjectedDepth::Scene && alphaOrder.runs.empty();
            // A previous early override is only a scheduling hint. Start on
            // D32 in that case to avoid copying a stock prefix back every frame.
            // A preprocessor sees resolvedDepth but can also draw to the bound
            // MSAA D32, even if it later declines the pass. Import that depth
            // at the projection boundary before sharing D32S8 for later draws.
            bool sharedDepth = depthPolicy != ProjectedDepth::Separate && !viewportPass && !earlyMaterialOverride;
            earlyMaterialOverride = false;
            bool earlyDrawn = false;
            if (sharedDepth) {
                mainDepth = shadowDepth;
                f.list->ClearDepthStencilView(mainDepth.view, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                    1.f, 0, 0, nullptr);
                restoreTargets(mainDepth);
            }
            const auto copyDepth = [&](unsigned descriptor, const auto& from, const auto& to) {
                CopyProjectedDepth(f.list.Get(), descriptor, from, to);
                if (timingCount==sceneTicks) ++f.timedProjectedCopies;
            };
            // Match DX9's solid-texel pass without invoking material selectors twice.
            // Scripts with target changes or clears remain ordering barriers.
            GeometryBatch stockBatch{Device(), anisoPointMipSupported};
            const auto stockLighting = layerListRecorded && !captureMesh && width == drawWidth && height == drawHeight
                ? StockLightingInputs(f, slot) : D3D12_GPU_DESCRIPTOR_HANDLE{};
            std::vector<std::pair<size_t, ID3D12PipelineState*>> pendingBlends;
            const auto drawStockBody = [&](size_t i, ID3D12PipelineState* pipeline, size_t offset) {
                setStockViewport(true);
                BindDrawTextures(f.list.Get(), draws[i], slot, false);
                if (stockLighting.ptr) f.list->SetGraphicsRootDescriptorTable(7, stockLighting);
                DrawMaterialGeometry(f, slot, f.list.Get(), draws[i], stockBatch,
                    f.constants->GetGPUVirtualAddress() + offset, nullptr, pipeline);
            };
            const auto flushBlends = [&] {
                for (const auto& [i, pipeline] : pendingBlends)
                    drawStockBody(i, pipeline, i * 2 * constantStride);
                pendingBlends.clear();
            };
            // Select once in authored order. Only the indexed draws are split
            // into runs, never the plugin callbacks or the scene materials.
            struct AlphaSelection {
                GeometryBatch batch;
                ID3D12PipelineState* pipeline;
                bool custom;
            };
            std::vector<std::optional<AlphaSelection>> ordered;
            if (!alphaOrder.runs.empty()) ordered.resize(draws.size());
            size_t queued = 0;
            const auto flushOrdered = [&] {
                if (!queued) return;
                for (const auto& run : alphaOrder.runs) {
                    auto& selected = ordered[run.draw];
                    if (!selected) continue;
                    Draw part = draws[run.draw];
                    part.first = run.first;
                    part.count = run.count;
                    const bool more = run.first + run.count < draws[run.draw].first + draws[run.draw].count;
                    setStockViewport(!selected->custom);
                    BindDrawTextures(f.list.Get(), part, slot, false);
                    if (!selected->custom && stockLighting.ptr) f.list->SetGraphicsRootDescriptorTable(7, stockLighting);
                    DrawMaterialGeometry(f, slot, f.list.Get(), part, selected->batch,
                        f.constants->GetGPUVirtualAddress() + run.draw * 2 * constantStride,
                        nullptr, selected->pipeline, SIZE_MAX, more);
                    if (!more) selected.reset();
                }
                queued = 0;
            };
            const int accessorySplit = app->AccessoryRenderSplitOrder();
            for (const auto phase : drawPhases) {
                if (!shadow && phase < DrawPhase::Opaque) continue;
                if (shadowDepth.resource && phase == DrawPhase::ProjectedAccessory) {
                    if (!sharedDepth) {
                        // With no early draws the stock MSAA depth is still at
                        // the clear value. A preprocessor may have recorded
                        // commands with the original DSV bound, so preserve it.
                        if (ordinaryMsaa && !viewportPass && !earlyDrawn) {
                            f.list->ClearDepthStencilView(shadowDepth.view,
                                D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.f, 0, 0, nullptr);
                        } else {
                            copyDepth(slot * 2, sceneDepth, shadowDepth);
                            f.list->ClearDepthStencilView(shadowDepth.view, D3D12_CLEAR_FLAG_STENCIL, 1.f, 0, 0, nullptr);
                        }
                        restoreTargets(shadowDepth);
                        // The imported depth now includes any plugin accessories.
                        // Keep it here unless a later material needs D32.
                        if (shareScene) {
                            sharedDepth = true;
                            mainDepth = shadowDepth;
                        }
                    }
                    batch.script.depth = shadowDepth;
                } else if (shadowDepth.resource && phase == DrawPhase::Opaque) {
                    // The prefix policy keeps all later draws on the original
                    // D32 surface, including viewport depth resolve and capture.
                    if (sharedDepth && !shareScene) {
                        sharedDepth = false;
                        mainDepth = sceneDepth;
                    }
                    if (!sharedDepth) copyDepth(slot * 2 + 1, shadowDepth, sceneDepth);
                    batch.script.depth = originalScriptDepth;
                    restoreTargets(sharedDepth ? mainDepth : sceneDepth);
                }
                if (phase == DrawPhase::Opaque) sceneStage(ProjectedDone);
                const bool shadowAccessories = phase == DrawPhase::ProjectedAccessory;
                const size_t count = shadowAccessories ? shadow->accessoryDraws.size() : draws.size();
                size_t firstGround = 0;
                unsigned groundCount = 0;
                const auto flushGround = [&] {
                    if (!groundCount) return;
                    const auto& pipeline = *groundPipeline;
                    Draw combined = draws[firstGround];
                    combined.count = groundCount;
                    BindDrawTextures(f.list.Get(), combined, slot, true);
                    f.list->OMSetStencilRef(pipeline.desc.DepthStencilState.StencilEnable ? 2 : 0);
                    setStockViewport(true);
                    DrawMaterialGeometry(f, slot, f.list.Get(), combined, stockBatch,
                        f.projectedConstants->GetGPUVirtualAddress() + shadow->constantsByDraw[firstGround] * constantStride,
                        nullptr, pipeline.pso.Get());
                    f.list->OMSetStencilRef(0);
                    groundCount = 0;
                };
                for (size_t ordinal = 0; ordinal < count; ++ordinal) {
                    const size_t i = shadowAccessories ? shadow->accessoryDraws[ordinal] : ordinal;
                    const auto& draw = draws[i];
                    const bool ground = ProjectedPhase(phase);
                    const bool edge = phase == DrawPhase::Edge;
                    const bool transparent = !ground && !edge && draw.alpha;
                    if (!EligibleDraw(draw, phase, shadow, accessorySplit) || (!ground && draw.materialAmbient[3] <= 0))
                        continue;
                    const bool silhouetteHull = app->antialiasing.silhouetteHullEnabled;
                    unsigned pso = GeometryPipelineIndex(draw, edge, silhouetteHull);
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
                        batch.preservePathOutline = edge && preserveOutline;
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
                    const bool overrideDraw = batch.ready || replacement;
                    const bool orderedAlpha = !ordered.empty() && phase == DrawPhase::Transparent &&
                        !draw.accessory && !draw.additive && batch.CanSplitAlpha();
                    if (!orderedAlpha) flushOrdered();
                    const bool stockAlpha = phase == DrawPhase::Transparent && !solidOffsets.empty() &&
                        !overrideDraw && !draw.accessory && !draw.additive;
                    // Flush while the pending PSOs still match the current depth surface.
                    if (!stockAlpha && !pendingBlends.empty()) flushBlends();
                    if (phase == DrawPhase::EarlyAccessory && overrideDraw) earlyMaterialOverride = true;
                    if (sharedDepth && !ground) {
                        // Selectors see the original D32 pipeline and script.
                        // Restore D32 before executing a selected material.
                        // Early and late copies use separate descriptors. The
                        // 6+slot range is free when main stencil isn't requested.
                        if (overrideDraw) {
                            if (phase != DrawPhase::EarlyAccessory)
                                copyDepth(slot * 2 + 1, shadowDepth, sceneDepth);
                            else if (earlyDrawn)
                                copyDepth(6 + slot, shadowDepth, sceneDepth);
                            sharedDepth = false;
                            mainDepth = sceneDepth;
                            restoreTargets(mainDepth);
                        } else {
                            fallback = MainStencilPipeline(index, mainDepth).pso.Get();
                        }
                    }
                    if (phase == DrawPhase::EarlyAccessory) earlyDrawn = true;
                    // Keep material selection per draw. Only stock triangles sharing one object's
                    // projected constants and an uninterrupted index range may be submitted together.
                    if (ground) {
                        const bool mergeable = !overrideDraw && draw.count % 3 == 0;
                        if (groundCount && (!mergeable || draw.count > UINT_MAX - groundCount ||
                            shadow->constantsByDraw[firstGround] != shadow->constantsByDraw[i] ||
                            size_t(draws[firstGround].first) + groundCount != draw.first))
                            flushGround();
                        if (mergeable) {
                            if (!groundCount) firstGround = i;
                            groundCount += draw.count;
                            batch.ClearSelection();
                            continue;
                        }
                    }
                    const bool lightBody = stockLighting.ptr && !overrideDraw && !ground && !edge;
                    if (lightBody) {
                        const auto& base = sharedDepth ? MainStencilPipeline(index, mainDepth).desc : desc;
                        fallback = StockLightingPipeline(fallback, base, redirected);
                    }
                    if (stockAlpha && solidOffsets[i]) drawStockBody(i, fallback, solidOffsets[i]);
                    if (orderedAlpha) {
                        if (replacement) {
                            fallback = replacement.Get();
                            f.materialPipelines.push_back(std::move(replacement));
                        }
                        // Reserve descriptors before the next selector checks capacity.
                        for (auto& binding : batch.bindings)
                            binding.inputTable = ScriptInputTable(f, slot, binding.inputs);
                        ordered[i].emplace(AlphaSelection{std::move(batch), fallback, overrideDraw});
                        batch.ClearSelection();
                        ++queued;
                        continue;
                    }
                    if (stockAlpha) {
                        // Keep even fully translucent foregrounds behind the solid pass.
                        pendingBlends.emplace_back(i, fallback);
                        continue;
                    }
                    const auto hostConstants = ground ? f.projectedConstants->GetGPUVirtualAddress() +
                        shadow->constantsByDraw[i] * constantStride : f.constants->GetGPUVirtualAddress() +
                        (i * 2 + unsigned(edge)) * constantStride;
                    // Keep the original depth, sample coverage and motion.
                    // Replaying after a full-screen replacement would fail the shell's strict
                    // LESS test against its own depth. Only divert native outline color.
                    const bool stockOutline = preserveOutline && edge && !overrideDraw;
                    if (stockOutline != drawingPathOutline) {
                        const auto& depth = redirected ? sceneDepth : mainDepth;
                        if (stockOutline) {
                            if (!pathOutline.resource)
                                pathOutline = BeginPathOutline(f, slot, drawWidth, drawHeight, depth.samples);
                            const D3D12_CPU_DESCRIPTOR_HANDLE colors[]{pathOutline.view, motionRtv, outlineRtv};
                            f.list->OMSetRenderTargets(aaEnabled && !redirected ? 3 : 1, colors, FALSE, &depth.view);
                        } else {
                            restoreTargets(depth);
                        }
                        drawingPathOutline = stockOutline;
                    }
                    BindDrawTextures(f.list.Get(), draw, slot, ground);
                    if (lightBody) f.list->SetGraphicsRootDescriptorTable(7, stockLighting);
                    if (ground) f.list->OMSetStencilRef(desc.DepthStencilState.StencilEnable ? 2 : 0);
                    // Stock MMD geometry uses the DX9 integer pixel center. Plugins
                    // select their own convention for each submitted pass.
                    setStockViewport(!overrideDraw);
                    const auto* shellDesc = sharedDepth ? &MainStencilPipeline(index, mainDepth).desc : &desc;
                    if (stockOutline && redirected) {
                        MmsDx12SceneTargetsV1 targets{};
                        targets.colorCount = 1;
                        targets.colors[0] = pathOutline;
                        targets.depth = sceneDepth;
                        const auto& pipeline = SceneGeometryPipeline(pso, targets);
                        fallback = pipeline.pso.Get();
                        shellDesc = &pipeline.desc;
                    }
                    if (edge && silhouetteHull && !app->WireframeRenderingEnabled() && !overrideDraw && fallback)
                        fallback = UraEdgePipeline(*shellDesc, fallback, redirected);
                    DrawMaterialGeometry(f, slot, f.list.Get(), draw, batch, hostConstants, std::move(replacement), fallback,
                        captureThisDraw ? i : SIZE_MAX);
                    if (ground) f.list->OMSetStencilRef(0);
                }
                flushGround();
                if (phase == DrawPhase::Transparent) {
                    flushOrdered();
                    flushBlends();
                }
                if (phase == DrawPhase::Opaque && app->GroundGridEnabled()) {
                    drawGroundGrid();
                    bindGeometry();
                }
                if (phase == DrawPhase::Opaque) sceneStage(OpaqueDone);
                if (phase == DrawPhase::Transparent) sceneStage(TransparentDone);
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
            aa.camera=motionWvp;aa.view=wv;
            if(geometry) {
                aa.vertexTicket=ticket;aa.vertexCount=ticket.count;
            }else {aa.vertexTicket={};aa.vertexCount=0;}
        }
        sceneStage(EdgesDone);
        if (sampleIndex && !redirected) {
            const bool srgb = resolvedDisplayColor != nullptr;
            D3D12_RESOURCE_BARRIER resolve[]={Barrier(f.multisampleColor.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,srgb?D3D12_RESOURCE_STATE_COPY_DEST:D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            f.list->ResourceBarrier(2,resolve);
            f.list->ResolveSubresource(srgb?resolvedDisplayColor.Get():f.color.Get(),0,f.multisampleColor.Get(),0,
                srgb?DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:DXGI_FORMAT_B8G8R8A8_UNORM);
            sceneStage(ResolveDone);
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
        } else {
            sceneStage(ResolveDone);
        }
        const UINT sceneEnd=timingCount==sceneTicks ? UINT(SceneDone) : 5u;
        stage(f.list.Get(),sceneEnd);
        if (!viewportPass) sceneStage(ViewportDepthDone);
        lists.push_back(f.list.Get());
        auto* present = f.list.Get();
        viewportNeedsFrame = false;
        if (viewportPass) {
            // Preprocessing shares the scene list. Only errors recorded after
            // this boundary can be isolated to the optional effect list.
            if (f.scriptRecordingError) std::rethrow_exception(f.scriptRecordingError);
            for (const auto& object : viewportFrames->objects) {
                if (object.kind != MMS_DX12_OBJECT_ACCESSORY) continue;
                auto& cache = mmeObjectModulation[kModelSlotCount + object.slot];
                if (cache.sceneColorFrame == renderSerial && cache.lateAccessoryShader)
                    cache.sceneModulation.retained = mmeShaderModulation;
            }
            auto* pluginDepth = redirected && sampleIndex ? f.resolvedDepth.Get() : ResolvePluginDepth(f.list.Get(), f, slot, mainDepth);
            // End this sample on the scene list. A discarded effect list
            // must not lose the boundary for the depth passed to the plugin.
            sceneStage(ViewportDepthDone);
            Check12(f.list->Close(), "native scene close");
            captureCleanup.openList = nullptr;
            OpenList(f, f.effectList);
            captureCleanup.openList = f.effectList.Get();
            MmsDx12ViewportFrameV1 frame{};
            DescribeViewportSnapshot(frame, *app, f, slot, world, view, projection, wvp, sampleInfo, f.effectList.Get());
            frameDataContexts[slot].motionReady = true;
            frame.commands = f.effectList.Get(); frame.depth = pluginDepth; frame.colorRtv = rtv;
            bindViewportMesh(frame);
            std::memcpy(frame.unjitteredWorldViewProjection, &motionWvp, sizeof(motionWvp));
            if (!sampleInfo) {
                frame.sceneRevision = layerProducers ? layerSceneRevision :
                    ViewportSceneRevision(frame, viewDraws->Table(), sampleTime.frame, sorting,
                                          sampleTime.advancing || captureEnabled);
            }
            uint32_t requestNextFrame = 0;
            frame.requestNextFrame = &requestNextFrame;
            OffscreenReplay replay{*this, *app, f, frame.vertices, slot, &frame, &motionWvp, &wv, selfShadow,
                projected ? &*projected : nullptr};
            bindViewRecorder(frame, replay);
            pluginUsed = true;
            const auto styles = viewDraws->Table().Styles();
            const auto materialShadows = viewDraws->Table().Shadows();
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
            const auto previousTlasSerial = f.rtTlasSerial;
            const auto pluginViewStart = f.pluginViewCount;
            const auto result = plugins::RecordDx12ViewportPass(frame, effectClocks, styles, materialShadows,
                outputs, postprocessImages, sampleInfo);
            Check12(Device()->GetDeviceRemovedReason(), "native viewport device removed during callback");
            const auto closed = f.effectList->Close();
            captureCleanup.openList = nullptr;
            // A callback may ignore an error after recording some commands.
            // Never submit its partial list or poison the next preview.
            const auto recordingError = std::exchange(f.scriptRecordingError, nullptr);
            const bool postprocessed = result == MMS_OK && SUCCEEDED(closed) && !recordingError;
            if (video && requestNextFrame > 1)
                throw std::runtime_error("DX12 video viewport callback returned an invalid sample request");
            if (postprocessed) {
                lastViewportDiscardReason.clear();
                viewportRecorded = true;
                lists.push_back(f.effectList.Get());
                viewportNeedsFrame = requestNextFrame != 0 && (video ||
                    (frame.sceneRevision != 0 && viewportScene.consecutivePoseChanges < 2));
            } else {
                f.rtTlasSerial = previousTlasSerial;
                f.DiscardPluginViews(pluginViewStart);
                if (!layerListRecorded) viewportScene.valid = false;
                if (video && recordingError) std::rethrow_exception(recordingError);
                if (video) throw std::runtime_error("DX12 video viewport callback failed: " +
                                                    std::to_string(result == MMS_OK ? MMS_E_FAILED : result));
                char closeHex[32]{};
                std::snprintf(closeHex, sizeof(closeHex), "0x%08lX", static_cast<unsigned long>(closed));
                std::string reason = "result=" + std::to_string(result) + " closeHr=" + closeHex;
                if (recordingError) {
                    std::string errorText;
                    try {
                        std::rethrow_exception(recordingError);
                    } catch (const std::exception& e) {
                        errorText = e.what();
                    } catch (...) {
                        errorText = "unknown exception";
                    }
                    reason += " recordingError=" + errorText;
                }
                if (reason != lastViewportDiscardReason) {
                    lastViewportDiscardReason = reason;
                    runtime_log::Write("DX12 viewport pass discarded: %s", reason.c_str());
                    static SRWLOCK discardLogLock = SRWLOCK_INIT;
                    AcquireSRWLockExclusive(&discardLogLock);
                    static wchar_t exePath[32768]{};
                    exePath[0] = L'\0';
                    const DWORD len = GetModuleFileNameW(nullptr, exePath, _countof(exePath));
                    if (len && len < _countof(exePath)) {
                        if (wchar_t* slash = std::wcsrchr(exePath, L'\\')) {
                            if (wcscpy_s(slash + 1, _countof(exePath) - (slash + 1 - exePath), L"cache") == 0) {
                                CreateDirectoryW(exePath, nullptr);
                                if (wcscat_s(exePath, L"\\logs") == 0) {
                                    CreateDirectoryW(exePath, nullptr);
                                    if (wcscat_s(exePath, L"\\dx12-viewport-discard.log") == 0) {
                                        FILE* logFile = nullptr;
                                        if (_wfopen_s(&logFile, exePath, L"a") == 0 && logFile) {
                                            SYSTEMTIME now{};
                                            GetLocalTime(&now);
                                            std::fprintf(logFile,
                                                "%04u-%02u-%02u %02u:%02u:%02u.%03u [tid=%lu] DX12 viewport pass discarded: %s\n",
                                                now.wYear, now.wMonth, now.wDay,
                                                now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
                                                GetCurrentThreadId(), reason.c_str());
                                            std::fflush(logFile);
                                            std::fclose(logFile);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    ReleaseSRWLockExclusive(&discardLogLock);
                }
            }
            if (FAILED(closed)) {
                f.effectList.Reset();
            }
            OpenList(f, f.presentList);
            present = f.presentList.Get();
            captureCleanup.openList = present;
            lists.push_back(present);
            if (!postprocessed && sceneTargets.colors[0].resource)
                PresentSceneColor(present, slot, sceneTargets.colors[0], viewportRtv);
        } else if (!layerListRecorded) {
            viewportScene.valid = false;
        }
        const UINT viewportEnd = timingCount == sceneTicks ? UINT(ViewportDepthDone) + 1 : sceneEnd + 1;
        stage(present,viewportEnd); // Viewport callback and its depth preparation.
        ID3D12Resource* beautyOutline = nullptr;
        D3D12_RESOURCE_BARRIER outlineBarrier{};
        if (pathOutline.resource) {
            // Both a declined preview and a partially transparent layer need
            // the normal outlined scene underneath the replacement image.
            outlineBarrier = Barrier(pathOutline.resource, D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            present->ResourceBarrier(1, &outlineBarrier);
            auto* resolved = PresentSceneColor(present, slot, pathOutline, viewportRtv, true);
            if (pathBeauty) beautyOutline = resolved;
        }
        const bool wroteHistory = AaFinish(present, slot, redirected, beautyOutline);
        if (layerListRecorded && layerRequestNextFrame != 0 &&
            (video || (layerSceneRevision != 0 && viewportScene.consecutivePoseChanges < 2)))
            viewportNeedsFrame = true;
        CompositeNamedLayers(present, f, slot, viewportRtv,
            (redirected && sceneTargets.depth.resource) ? sceneTargets.depth : mainDepth, beautyOutline);
        if (pathOutline.resource) {
            std::swap(outlineBarrier.Transition.StateBefore, outlineBarrier.Transition.StateAfter);
            present->ResourceBarrier(1, &outlineBarrier);
        }
        if (accessoryUsesScreen) CaptureAccessoryScreen(present, f.color.Get());
        const bool finished = !viewportNeedsFrame;
        if ((video ? finished : bool(swap)) && postprocess) {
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
                mesh ? mesh->Read(meshSource()).vertices : nullptr, geometry ? ticket.count : 0u, true};
            post.frameDataContext = &frameDataContexts[slot];
            post.queryData = [](void* ctx, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
                if (!ctx || !dataId.data || !dataId.bytes || dataId.bytes >= 256u) return MMS_E_ARGUMENT;
                char idBuf[256];
                std::memcpy(idBuf, dataId.data, static_cast<size_t>(dataId.bytes));
                idBuf[dataId.bytes] = '\0';
                return QueryFrameData(ctx, idBuf, outStruct, outSize);
            };
            PluginRecording recording{*this, f, viewportRtv, slot};
            const auto recorded = plugins::RecordDx12Postprocess(post,
                {&recording, PluginRecording::Begin, PluginRecording::Finish});
            Check12(Device()->GetDeviceRemovedReason(), "native device removed during postprocess");
            if (video && recorded != MMS_OK)
                throw std::runtime_error("DX12 export postprocess failed: " + std::to_string(recorded));
            OpenList(f, f.postprocessTail);
            present = f.postprocessTail.Get();
            captureCleanup.openList = present;
            lists.push_back(present);
        }
        stage(present,viewportEnd+1); // Anti-aliasing, layer composition and postprocessing.
        const bool timingCapture = timed && !video && !TimingCaptureDirectory().empty();
        if (!video) {
            DrawRigidBodyDebug(app, present, f, viewportRtv, motionWvp);
            DrawHud(app,present,f,slot,timingCapture && TimingCaptureDisplayEnabled());
        }
        if (timingCapture) present->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + timingCount-1);
        const bool preview = video && finished && !image_sequence::StillActive(app);
        if(captureEnabled || (video && finished) || timingCapture){
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT rows;UINT64 rowBytes,total;
            auto desc=f.color->GetDesc();Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,&rows,&rowBytes,&total);
            auto* readback = video ? videoReadbacks.Writable() : nullptr;
            if (video && !readback) throw std::runtime_error("native video readback queue full");
            if (readback) {
                readback->footprint = footprint;
                readback->bytes = total;
            }
            auto& capture = readback ? readback->buffer : f.capture;
            Buffer(capture,total,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);present->ResourceBarrier(1,&b);
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=f.color.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=capture.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=footprint;
            present->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            if (preview) recordingPreview.Record(app->RecordingWindow(), Device(), skin.Queue(), present, f.color.Get(), slot);
            b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
        }else b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT);
        present->ResourceBarrier(1,&b);
        if (timed) {
            if (!timingCapture) present->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + timingCount-1);
            // Empty scenes never submitted a skin list. Leave both pairs of
            // unwritten queries out of the resolve and the CPU read range.
            const UINT offset = geometry ? 0 : 2;
            const UINT end = geometry ? timingStride + (f.timedReadback ? readbackTicks : 0) : timingCount;
            present->ResolveQueryData(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex + offset,
                end - offset, f.timestamps.Get(), offset * sizeof(UINT64));
        }
        if (captureMesh) RecordMeshCaptureCopies(present, geometry, ticket);
        Check12(present->Close(),"native close");
        captureCleanup.openList = nullptr;
        std::vector<ViewHistory> pendingViews;
        if (views && views->admitted) {
            const auto* source = mesh ? &mesh->Read(meshSource()) : nullptr;
            const auto retainedStart = f.retained.size();
            bool recordingViews = false;
            try {
                OpenList(f, f.viewList);
                recordingViews = true;
                RecordSceneViews(f, slot, f.viewList.Get(), *views, sampleTime, source,
                                 clear, sorting, outlines, projected ? &*projected : nullptr, pendingViews);
                const auto closed = f.viewList->Close();
                recordingViews = false;
                Check12(closed, "native camera views close");
                Check12(Device()->GetDeviceRemovedReason(), "native camera device removed");
                lists.push_back(f.viewList.Get());
                views->accepted = true;
            } catch (...) {
                // The main viewport has its own closed lists. No discarded
                // transition or copy can affect the next use of this slot.
                if (recordingViews) f.viewList->Close();
                f.viewList.Reset();
                f.retained.resize(retainedStart);
                f.views.clear();
                pendingViews.clear();
                Check12(Device()->GetDeviceRemovedReason(), "native camera device removed");
            }
        } else if (!f.views.empty()) {
            f.views.clear();
            f.viewList.Reset();
        }
        if (!views || !views->admitted || !views->shadowSize) viewShadowFrames[slot] = {};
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
        if (mesh) mesh->Read(meshSource());
        // Release unused targets when a producer stops requesting a view.
        f.pluginViews.resize(f.pluginViewCount);
        if (audit) QueryPerformanceCounter(&audit->queue);
        if (detail) detail->Mark(Stage::Queue);
        const bool hiddenForAsync = swap && (!(GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) ||
            !(GetWindowLongPtrW(presentationWindow, GWL_STYLE) & WS_VISIBLE));
        const bool asyncSubmit = swap && nonblocking && !hiddenForAsync && !video && !captureMesh &&
            !captureEnabled && !views && !audit && !timed && !preview &&
            !f.scriptRecordingError && viewportPresented &&
            Dx12RenderSubmitWorker::Enabled();
        if (asyncSubmit) {
            if (!recordedDeformation) lastDeformation.reset();
            else if (!mergeFaces && !postSkinBounds) lastDeformation = sampleTime;
            captureCleanup.submitted = true;
            if (geometry) {
                f.indicesReady = true;
                f.syncedIndices = recordedIndices;
            }
            if (detail) detail->Mark(Stage::Executed);
            readback.Executed(lists.data(), lists.size());
            bool retained = !geometry || skin.RetainForQueuedGraphics(ticket, gpu::Skinning::InputUse::Final);
            if (retained && motionValid && previous.vertexTicket.slot != ticket.slot)
                retained = skin.RetainForQueuedGraphics(previous.vertexTicket);
            if (detail) detail->Mark(Stage::Retained);
            const UINT64 targetSeq = ++sequence;
            f.done = targetSeq;
            readback.Signaled(fence.Get(), targetSeq, S_OK);
            if (fontUpload.revision) hudFrames[slot].font = fontUpload;
            if (!retained) throw std::runtime_error(skin.Error());
            lastSlot = slot;
            lastTicket = ticket;
            lastSorted = sorting;
            lastDepth = {wv._13, wv._23, wv._33, wv._43};
            viewHistory.clear();
            if (wroteHistory && !captureMesh) {
                aaLastSlot = slot;
                aaSamples = std::min(aaSamples + 1, 64u);
                aaTime = sampleTime;
                aaIndexRevision = indexRevision;
                aaBackground = app->state.blackBackgroundEnabled;
                aaWireframe = app->WireframeRenderingEnabled();
            }
            if (viewportRecorded) historySubmission = {app, sampleTime.scene, f.done};
            ComPtr<ID3D12CommandQueue> queueRef = skin.Queue();
            ComPtr<ID3D12Fence> fenceRef = fence;
            ComPtr<IDXGISwapChain3> swapRef = swap;
            auto listCopy = lists;
            auto* drainFlag = &asyncNeedsDrain;
            auto* signalFailedFlag = &asyncSignalFailed;
            auto* deferredFlag = &lastAsyncPresentDeferred;
            submitWorker.Submit(slot, [queueRef, fenceRef, swapRef, listCopy = std::move(listCopy),
                                       targetSeq, drainFlag, signalFailedFlag, deferredFlag]() {
                queueRef->ExecuteCommandLists(static_cast<UINT>(listCopy.size()), listCopy.data());
                const HRESULT sig = queueRef->Signal(fenceRef.Get(), targetSeq);
                if (FAILED(sig)) {
                    drainFlag->store(true, std::memory_order_release);
                    signalFailedFlag->store(true, std::memory_order_release);
                    Check12(sig, "native async signal");
                }
                const HRESULT hr = swapRef->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
                if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
                    deferredFlag->store(true, std::memory_order_release);
                    return;
                }
                deferredFlag->store(false, std::memory_order_release);
                if (FAILED(hr)) {
                    drainFlag->store(true, std::memory_order_release);
                    Check12(hr, "native async present");
                }
            }, true);
            if (detail) detail->Mark(Stage::Signaled);
            return true;
        }
        skin.Queue()->ExecuteCommandLists(static_cast<UINT>(lists.size()), lists.data());
        // Unsplit geometry first reaches the queue here. A failed signal or
        // delayed Present cannot undo a submitted deformation.
        if (!recordedDeformation) lastDeformation.reset();
        else if (!mergeFaces && !postSkinBounds) lastDeformation = sampleTime;
        captureCleanup.submitted = true;
        // Only submitted commands change the device resource state. A failed
        // signal must leave its contents unknown, even after an in-place sort.
        if (geometry) {
            f.indicesReady = true;
            f.syncedIndices = {};
        }
        if (detail) detail->Mark(Stage::Executed);
        readback.Executed(lists.data(), lists.size());
        // Only this submission reads the source vertices. Temporal history
        // retains the skinned output independently of the input stream.
        bool retained = !geometry || skin.RetainForQueuedGraphics(ticket, gpu::Skinning::InputUse::Final);
        if (retained && motionValid && previous.vertexTicket.slot != ticket.slot)
            retained = skin.RetainForQueuedGraphics(previous.vertexTicket);
        if (detail) detail->Mark(Stage::Retained);
        // The preview admission fence also covers the skinning slot's reuse
        // signal. Its next Submit can then reuse a slot without a CPU wait.
        const auto signal = SignalNext();
        readback.Signaled(fence.Get(), sequence, signal);
        Check12(signal,"native signal");f.done=sequence;
        if (views && views->accepted)
            for (auto& image : views->pending) image->completion = f.done;
        if (geometry) f.syncedIndices = recordedIndices;
        if (video && finished) videoReadbacks.Submitted(sequence, video->outputFrame);
        if (preview) {
            recordingPreview.Present();
            if (!video->outputFrame)
                runtime_log::Trace("DX12 recording preview GPU=%u hr=0x%08lx", unsigned(recordingPreview.Active()), recordingPreview.Status());
        }
        if (detail) detail->Mark(Stage::Signaled);
        // A recording failure before submission must leave the slot cold.
        if (fontUpload.revision) hudFrames[slot].font = fontUpload;
        // Only a submitted list has populated the device-local buffers.
        // Earlier slots retain their own topology until their fences pass.
        if (timed) {
            f.timingPending = true;
            f.timedFrame = sampleTime.frame;
            f.timedSkin = geometry;
            f.timedVertices = ticket.count;
            f.timedSkinSlot = ticket.slot;
            f.timedGeometryRevision = geometryRevision;
            f.timedVertexBytes = ticket.vertexUploadBytes;
            f.vertexSeedBytes = ticket.vertexSeedBytes;
            f.positionDispatches = ticket.positionDispatches;
            f.timedVertexCopies = ticket.vertexCopies;
            f.timedSceneSamples = redirected ? sceneTargets.colors[0].samples.Count : 1u << sampleIndex;
            f.timedLayerList = layerListRecorded;
            f.timedSrgbCopy = sampleIndex && !redirected && resolvedDisplayColor;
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
            if (detail) detail->Mark(Stage::Visible);
            if (audit) {
                frame_rate::audit::State().presentStats.Before(swap.Get(), f.renderSerial, generation);
                schedule->Begin(DispatchLog::Present);
                audit->flags = flags;
                audit->submitted = f.done;
                audit->before = fence->GetCompletedValue();
                QueryThreadCycleTime(GetCurrentThread(), &audit->presentCycles);
                QueryPerformanceCounter(&audit->present);
            }
            const auto injected = views && views->presentFailureForTesting
                ? views->presentFailureForTesting(views->presentTestContext, flags) : S_OK;
            const auto hr = FAILED(injected) ? injected : swap->Present(0, flags);
            if (audit) {
                QueryPerformanceCounter(&audit->done);
                QueryThreadCycleTime(GetCurrentThread(), &audit->doneCycles);
                audit->after = fence->GetCompletedValue();
                audit->result = hr;
                schedule->End(DispatchLog::Present);
            }
            if (flags && hr == DXGI_ERROR_WAS_STILL_DRAWING) {
                if (audit) ++frame_rate::audit::State().pending.rejected;
                if (detail) frame_rate::audit::State().stages.Retry(true, audit->start, audit->done);
                return false;
            }
            Check12(hr, "native present");
            if (views && views->accepted) viewHistory.swap(pendingViews);
            else if (!views) viewHistory.clear();
            if (wroteHistory && !captureMesh) {
                aaLastSlot=slot;
                aaSamples=std::min(aaSamples+1,64u);
                aaTime=sampleTime;
                aaIndexRevision=indexRevision;
                aaBackground=app->state.blackBackgroundEnabled;
                aaWireframe=app->WireframeRenderingEnabled();
            }
            if (audit) {
                audit->serial = f.renderSerial;
                if (timed) {
                    auto& recorder = frame_rate::audit::State();
                    f.auditRow = recorder.rows.size();
                    // Capture copies have different marker boundaries. Only
                    // calibrate ordinary previews with valid fence readings.
                    if (!captureEnabled && !captureMesh && !timingCapture &&
                        audit->before != UINT64_MAX && audit->after != UINT64_MAX)
                        recorder.clock.Presented(f.renderSerial, generation, timestampFrequency,
                            audit->done.QuadPart, recorder.frequency.QuadPart,
                            [&](UINT64* gpu, UINT64* cpu) { return skin.Queue()->GetClockCalibration(gpu, cpu); });
                }
                frame_rate::audit::State().presentStats.After(swap.Get(), f.renderSerial);
                audit->textureRevision = textureCacheRevision;
                audit->textures = static_cast<unsigned>(textures.size());
            }
            if (viewportRecorded) historySubmission = {app, sampleTime.scene, f.done};
            if (!viewportPresented) {
                viewportPresented = true;
                runtime_log::Trace("DX12 viewport presented first frame");
            }
            return true;
        }
        return finished;
    }
    bool ConsumeVideo(bool drain, D3D12VideoConsumer consume, void* context) {
        return videoReadbacks.Consume(drain, fence->GetCompletedValue(),
            [&](VideoReadback& frame, UINT64 done, unsigned output) {
                Wait(done);
                Check12(Device()->GetDeviceRemovedReason(), "native export device removed before publication");
                const auto& layout = frame.footprint;
                if (layout.Footprint.Width != width || layout.Footprint.Height != height)
                    throw std::runtime_error("native video size changed during readback");
                void* pixels = nullptr;
                D3D12_RANGE range{0, size_t(frame.bytes)};
                Check12(frame.buffer->Map(0, &range, &pixels), "native video map");
                struct Unmap {
                    ID3D12Resource* buffer;
                    ~Unmap() {
                        const D3D12_RANGE written{0, 0};
                        buffer->Unmap(0, &written);
                    }
                } mapped{frame.buffer.Get()};
                return consume(context, {static_cast<const unsigned char*>(pixels) + layout.Offset,
                    layout.Footprint.RowPitch, size_t(frame.bytes - layout.Offset), width, height, output});
            });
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
        Check12(SignalNext(),"validation signal");f.done=sequence;WaitAll();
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
// Preview and export share the UI thread. If the queue cannot establish a
// last completion point, keep all referenced resources and plugin leases
// alive. Do not accumulate more renderers while retirement is outstanding.
struct RetireNative {
    static inline Native* deferred=nullptr;
    void operator()(Native* renderer) const noexcept {
        renderer->submitWorker.Stop();
        if (renderer->CanRetire(false)) { delete renderer; return; }
        renderer->preparationWorker.Stop();
        renderer->CloseWindows();
        renderer->retiredNext=deferred;
        deferred=renderer;
        runtime_log::Write("DX12 renderer retained until queue completion");
    }
    static void Collect() noexcept {
        while (deferred && deferred->CanRetire(true)) {
            auto* completed=deferred;
            deferred=completed->retiredNext;
            delete completed;
        }
    }
};
using NativeOwner=std::unique_ptr<Native,RetireNative>;
NativeOwner NewNative() {
    RetireNative::Collect();
    if (RetireNative::deferred) throw std::runtime_error("DX12 queue retirement pending");
    return NativeOwner(new Native());
}
NativeOwner native;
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
thread_local bool renderingPreview = false;
thread_local bool releaseAfterPreview = false;
void ReleaseNativeRenderer() {
    previewTeardownDeferred = false;
    if (native && native->viewportPresented) previewFallbackFrame = true;
    native.reset();
}
std::string status="disabled";

// Standalone preview callers and the first sample of each export frame
// borrow the MMD device camera at the adapter boundary.
FrameCameraMatrices CaptureFrameCamera(MMDApp& app, const float world[16]) {
    const auto* renderer = app.Renderer();
    if (!world || !renderer || !renderer->device) throw std::runtime_error("Missing viewport camera");
    D3DMATRIX view{}, projection{};
    Check12(renderer->device->GetTransform(D3DTS_VIEW, &view), "read viewport camera");
    Check12(renderer->device->GetTransform(D3DTS_PROJECTION, &projection), "read viewport projection");
    FrameCameraMatrices camera;
    std::copy_n(world, 16, camera.world);
    std::memcpy(camera.view, &view, sizeof(view));
    std::memcpy(camera.projection, &projection, sizeof(projection));
    return camera;
}
struct VideoSession {
    MMDApp* app = nullptr;
    HWND window = nullptr;
    uint64_t start = 0, scene = 0, revision = 0;
    uint32_t frame = UINT32_MAX, samples = 0, mode = 0;
    int timelineFrame = 0;
    double timelineSeconds = 0;
    FrameCameraMatrices camera{};
    unsigned width = 0, height = 0;
    bool ready = false;
    NativeOwner renderer;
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

const char* NativeVideoSceneBlocker(MMDApp* app, uint32_t mode) {
    if (!enabled) return "DX12 disabled";
    if (plugins::Dx9ViewportFallbackActive()) return "DX9 viewport selected";
    if (!MmeAllowsNativeViewport(app, mode)) return "legacy MME";
    if (app->AviStereoOutput()) return "stereo";
    if (mmv4mms::Active()) return "MMV";
    if (NativeBakePreviewActive() || deformed_mesh_capture::Active() || native_mesh::BakeCaptureActive())
        return "mesh capture";
    if (!mesh_bake_cache::SupportsNativeMeshReplay()) return "mesh replay";
    return nullptr;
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
    if (renderingPreview) {
        releaseAfterPreview = true;
        return;
    }
    RetireNative::Collect();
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
    native->viewHistory.clear();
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
    return HasNativeExportPipeline(mode) && !NativeVideoSceneBlocker(app, mode);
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
        const bool mainPass = plugins::HasDx12VideoExportPass(mode);
        const bool post = plugins::HasDx12Postprocess(mode);
        const bool layers = plugins::HasDx12LayerProducers();
        const bool deform = plugins::HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN);
        const char* blocker = (mainPass || post) ? NativeVideoSceneBlocker(app, mode)
            : "no main or postprocess opt-in for this mode";
        if (!blocker) videoSession.mode = mode;
        // Layer and deformer registrations carry no export mode in ABI 1.0.
        // Report skipped stages without implicitly opting them into a new route.
        if (blocker && (mainPass || post || layers || deform)) {
            status = std::string("DX9 export, DX12 stages skipped: ") + blocker;
            runtime_log::Write("%s (mode=%u main=%d postprocess=%d layers=%d gpuPostSkin=%d)",
                status.c_str(), mode, mainPass, post, layers, deform);
            runtime_log::Trace("%s (mode=%u main=%d postprocess=%d layers=%d gpuPostSkin=%d)",
                status.c_str(), mode, mainPass, post, layers, deform);
        }
    }
    if (!videoSession.mode) return D3D12VideoSample::Inactive;
    try {
        if (NativeVideoSceneBlocker(app, videoSession.mode) || CurrentVideoExportMode(app) != videoSession.mode ||
            app->SceneGeneration() != videoSession.scene)
            throw std::runtime_error("DX12 video viewport is unavailable for the active scene or export settings");
        const int width = !still && app->AviOutputWidth() > 0 ? app->AviOutputWidth() : app->RenderWidth();
        const int height = !still && app->AviOutputHeight() > 0 ? app->AviOutputHeight() : app->RenderHeight();
        if (width <= 0 || height <= 0 || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || (!still && app->state.recordedFrameCount < 0))
            throw std::runtime_error("DX12 video dimensions or frame index invalid");
        if (!videoSession.renderer) {
            auto renderer = NewNative();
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
            runtime_log::Write("DX12 export mode=%u deviceGeneration=%llu main=%d postprocess=%d layers=%d gpuPostSkin=%d",
                videoSession.mode, static_cast<unsigned long long>(renderer->generation), renderer->videoViewportPass,
                plugins::HasDx12Postprocess(videoSession.mode), plugins::HasDx12LayerProducers(),
                plugins::HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN));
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
            videoSession.camera = CaptureFrameCamera(*app, world);
            videoSession.width = unsigned(width);
            videoSession.height = unsigned(height);
            videoSession.frame = frame;
            videoSession.samples = 0;
            videoSession.ready = false;
            videoSession.revision = app->SceneRevision();
            videoSession.timelineFrame = timelineFrame;
            videoSession.timelineSeconds = seconds;
        } else if (videoSession.revision != app->SceneRevision() || videoSession.timelineSeconds != seconds ||
                   videoSession.width != unsigned(width) || videoSession.height != unsigned(height)) {
            throw std::runtime_error("DX12 video scene changed while accumulating");
        }
        if (!videoSession.ready) {
            if (videoSession.samples >= MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES)
                throw std::runtime_error("DX12 video sample limit reached");
            const VideoSampleInput sample{unsigned(width), unsigned(height), frame, videoSession.samples++,
                                          videoSession.timelineFrame, videoSession.timelineSeconds, videoSession.mode};
            videoSession.ready = videoSession.renderer->Render(app, videoSession.camera, &sample);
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
bool D3D12VideoPreviewFallbackDue(MMDApp* app) noexcept {
    if (!D3D12VideoExportActive(app) || !videoSession.renderer || IsIconic(app->RecordingWindow())) return false;
    auto& renderer = *videoSession.renderer;
    const auto now = GetTickCount64();
    if (renderer.recordingPreview.Active() || now < renderer.nextFallbackPreview) return false;
    renderer.nextFallbackPreview = now + 100;
    return true;
}
bool ConsumeD3D12VideoFrames(MMDApp* app, bool drain, D3D12VideoConsumer consume, void* context) noexcept {
    if (!consume || !D3D12VideoExportActive(app) || !videoSession.ready || !videoSession.renderer) return false;
    const bool still = image_sequence::StillActive(app);
    if (CurrentVideoExportMode(app) != videoSession.mode ||
        videoSession.scene != app->SceneGeneration() || videoSession.revision != app->SceneRevision() ||
        videoSession.timelineSeconds != ExportCursorSeconds(app, still) ||
        videoSession.frame != (still ? 0u : uint32_t(app->state.recordedFrameCount))) return false;
    try { return videoSession.renderer->ConsumeVideo(drain, consume, context); }
    catch (const std::exception& error) {
        status = error.what();
        runtime_log::Write("DX12 video readback failed: %s", status.c_str());
        return false;
    }
}
bool ReadD3D12VideoFrame(MMDApp* app, void* pixels, std::size_t bytes, std::size_t topDownPitch) noexcept {
    struct Copy {
        void* pixels;
        size_t bytes, topDownPitch;
        bool read = false;
    } copy{pixels, bytes, topDownPitch};
    return ConsumeD3D12VideoFrames(app, true, [](void* context, const D3D12VideoFrame& frame) {
        auto& dst = *static_cast<Copy*>(context);
        const auto rowBytes = size_t(frame.width) * 4;
        const auto stride = dst.topDownPitch ? dst.topDownPitch : rowBytes;
        if (dst.read || !dst.pixels || !rowBytes || stride < rowBytes ||
            dst.bytes % stride || dst.bytes / stride != frame.height) return false;
        for (unsigned row = 0; row < frame.height; ++row) {
            const unsigned target = dst.topDownPitch ? row : frame.height - row - 1;
            std::memcpy(static_cast<unsigned char*>(dst.pixels) + target * stride,
                        static_cast<const unsigned char*>(frame.pixels) + row * frame.pitch, rowBytes);
        }
        dst.read = true;
        return true;
    }, &copy) && copy.read;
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
    native->viewHistory.clear();
    native->aaSamples = 0;
    native->viewportScene.valid = false;
}
HANDLE ArmPlaybackFenceWake() noexcept {
    static const bool enabled = [] {
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"MMS_DX12_PLAYBACK_FENCE_WAKE", value, ARRAYSIZE(value)) != 1 ||
            value[0] != L'0';
    }();
    return enabled && native ? native->playbackWake.Arm(native->fence.Get(), native->sequence) : nullptr;
}
HANDLE CurrentPlaybackFenceWake() noexcept {
    return native ? native->playbackWake.Current(native->sequence) : nullptr;
}
bool DeferBusyD3D12Viewport() {
    if (!native || native->captureEnabled || !native->sequence) return false;
    if (native->asyncSignalFailed.load(std::memory_order_acquire)) return false;
    if (native->submitWorker.Pending()) {
        native->previewRetry = true;
        return true;
    }
    if (native->lastAsyncPresentDeferred.exchange(false, std::memory_order_acq_rel)) {
        native->previewRetry = true;
        return true;
    }
    // UINT64_MAX signals device removal. Let the normal render/error path
    // retire the device instead of retrying forever.
    if (native->fence->GetCompletedValue() >= native->sequence) return false;
    native->previewRetry = true;
    return true;
}
static D3D12ViewportResult RenderViewportBatch(MMDApp* app, const float world[16], bool interactive,
                                               SceneViews* views, const FrameCameraMatrices* captured = nullptr) {
    using Result = D3D12ViewportResult;
    if (renderingPreview) return Result::Unavailable;
    struct RenderGuard {
        ~RenderGuard() {
            renderingPreview = false;
            if (releaseAfterPreview) {
                releaseAfterPreview = false;
                ShutdownD3D12Native();
            }
        }
    } guard;
    renderingPreview = true;
    if(!enabled || plugins::Dx9ViewportFallbackActive() || !FrameViewportRenderable(app))return Result::Unavailable;
    // A scene mutation defers the preview teardown until frames run again.
    // Complete it here, in the first frame after the mutation, so the legacy
    // fallback below fills the presentation rectangle in the same frame.
    if (previewTeardownDeferred) {
        previewTeardownDeferred = false;
        if (native && MmeAllowsNativeViewport(app) &&
            !app->RecordingWindow() && !app->FloatingWindow() && !app->FullscreenMode()) {
            // Keep the swapchain and child windows alive across PMM switches so
            // the previous presented frame stays visible until the new scene flips.
            try { native->WaitAll(); } catch (...) {}
            native->viewHistory.clear();
            native->frameDataContexts = {};
            for (auto& entry : native->mmeObjectModulation) entry = {};
            native->mmeModulationScene = UINT64_MAX;
            native->mmeShaderModulation = {};
            native->pendingPlaybackSample = {};
            native->viewportNeedsFrame = false;
            native->lastViewportDiscardReason.clear();
            native->aaSamples = 0;
            native->aaTime = {};
            native->aaIndexRevision = 0;
            native->historySubmission = {};
            for (auto& af : native->aaFrames) {
                af.vertexCount = 0;
                af.camera = {};
                af.view = {};
                af.jitter[0] = af.jitter[1] = 0.f;
            }
            native->viewportScene.valid = false;
        } else {
            ReleaseNativeRenderer();
        }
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
        if(app->RecordingWindow()||app->FloatingWindow()||app->FullscreenMode()) {
            SuspendD3D12Native();
            status="D3D9 fallback: recording/floating/fullscreen";
            return Result::Unavailable;
        }
        // A parked preview (recording/floating/fullscreen or bake capture)
        // resumes on the same device and keeps its compiled pipelines.
        if (native) native->ResumePresentation();
        if(!native){native=NewNative();native->Initialize(app->MainWindow(),validationEnabled);}
        const bool nonblocking = interactive && !native->captureEnabled && !meshCapture.active;
        if (nonblocking && DeferBusyD3D12Viewport()) return Result::Deferred;
        const auto camera = captured ? *captured : CaptureFrameCamera(*app, world);
        native->previewRetry = !native->Render(app, camera, nullptr, nonblocking, views);
        status = views && views->unsupportedSamples ? "D3D12 auxiliary view MSAA unsupported" :
            views && !views->admitted ? "D3D12 auxiliary view memory budget exceeded" :
            views && !views->accepted ? "D3D12 auxiliary views discarded" : "D3D12 native active";
        if (!native->previewRetry) previewRecoveryPending = false;
        return native->previewRetry ? Result::Deferred : Result::Presented;
    } catch (const DeformerFailure& error) {
        status = error.what();
        runtime_log::Write("D3D12 native frame discarded: %s", status.c_str());
        // Retire the submitted skinning work and all dependent history. A
        // failed plugin must not permanently disable the user's DX12 choice.
        ReleaseNativeRenderer();
        if (meshCapture.active) {
            meshCapture.error = status;
            meshCapture.ready = false;
            return Result::Presented;
        }
        return Result::Unavailable;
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
        } else if (!views) enabled = false;
        return Result::Unavailable;
    }
}
D3D12ViewportResult RenderD3D12Viewport(MMDApp* app, const float world[16], bool interactive) {
    return RenderViewportBatch(app, world, interactive, nullptr);
}
D3D12ViewportResult RenderD3D12Viewport(MMDApp* app, const FrameCameraMatrices& camera, bool interactive) {
    return RenderViewportBatch(app, camera.world, interactive, nullptr, &camera);
}

bool RenderD3D12SceneViews(MMDApp* app, const float world[16], const D3D12SceneView* views,
                          std::size_t count, D3D12SceneConsumer record, void* user, D3D12SceneCapture* capture) {
    if (renderingPreview || !app || !world || !views || !count || !record ||
        GetWindowThreadProcessId(app->MainWindow(), nullptr) != GetCurrentThreadId() ||
        (g_Block && app != g_Block) || app->SceneMutationInProgress() || app->sceneRecoveryPending ||
        meshCapture.active || !D3D12NativeEligible(app)) return false;
    SceneViews batch{{}, record, user};
    D3D12SceneCapture result;
    if (count > batch.cameras.max_size()) return false;
    const auto finite = [](float v) { return std::isfinite(v); };
    if (!std::all_of(world, world + 16, finite)) return false;
    try {
        batch.cameras.reserve(count);
        if (capture) {
            batch.lease = true;
            batch.readback = capture->readback;
            batch.presentFailureForTesting = capture->presentFailureForTesting;
            batch.presentTestContext = capture->presentTestContext;
            batch.pending.reserve(count);
            result.images.reserve(count);
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto& v = views[i];
            if (v.height && std::uint64_t(v.width) * 4 > v.maximumImageBytes / v.height) {
                status = "D3D12 auxiliary view image budget exceeded";
                return false;
            }
            if (!v.id || !v.width || !v.height || v.width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
                (v.samples != 1 && v.samples != 2 && v.samples != 4 && v.samples != 8) ||
                v.height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
                !std::all_of(v.world, v.world + 16, finite) || !std::all_of(v.view, v.view + 16, finite) ||
                !std::all_of(v.projection, v.projection + 16, finite) ||
                !finite(v.eye.offsetX) || !finite(v.eye.offsetY) || !finite(v.eye.distance) || !finite(v.eye.fovDegrees) ||
                std::any_of(batch.cameras.begin(), batch.cameras.end(),
                            [&](const auto& old) { return old.id == v.id; })) return false;
            batch.cameras.push_back(v);
        }
    } catch (...) { return false; }
    HostMmeEffectClock().BeginFrame();
    if (RenderViewportBatch(app, world, capture && capture->nonblocking, &batch) != D3D12ViewportResult::Presented ||
        !batch.accepted)
        return false;
    if (capture) {
        if (batch.pending.size() != count) return false;
        for (auto& image : batch.pending) result.images.emplace_back(std::move(image));
        capture->images.swap(result.images);
    }
    return true;
}

bool RenderD3D12Native(MMDApp* app, const float world[16]) {
    if (renderingPreview) return false;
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
#include "playback_fence_wake.hpp"
namespace mikumikustudio {
HANDLE ArmPlaybackFenceWake() noexcept { return nullptr; }
HANDLE CurrentPlaybackFenceWake() noexcept { return nullptr; }
void EnableD3D12Cpu(bool) {}
namespace {
const char* status = "DX12 features are disabled in this build";
}
void EnableD3D12Native(bool enabled,bool) {
    status=enabled?"DX12 features are disabled in this build":"disabled";
}
bool RenderD3D12Native(MMDApp*,const float[16]) {return false;}
bool RenderD3D12SceneViews(MMDApp*, const float[16], const D3D12SceneView*, std::size_t,
                          D3D12SceneConsumer, void*, D3D12SceneCapture*) { return false; }
D3D12ViewportResult RenderD3D12Viewport(MMDApp*, const float[16], bool) { return D3D12ViewportResult::Unavailable; }
D3D12ViewportResult RenderD3D12Viewport(MMDApp*, const FrameCameraMatrices&, bool) { return D3D12ViewportResult::Unavailable; }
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
bool ConsumeD3D12VideoFrames(MMDApp*, bool, D3D12VideoConsumer, void*) noexcept {return false;}
bool D3D12VideoPreviewFallbackDue(MMDApp*) noexcept {return false;}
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
