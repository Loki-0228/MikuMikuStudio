#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/viewport_render_scale.hpp"
#if defined(MMD_ENABLE_DX12) && MMD_ENABLE_DX12
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/viewport_presentation_windows.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/model_alpha_pass.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/mmv4mms.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/deformed_mesh_capture.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/transparent_capture.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <mms/dx12_viewport.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <numeric>
#include <regex>
#include "fxaa_shader.hpp"
#include "smaa_shader.hpp"
#include "antialias_shader.hpp"
#include "../../third_party/smaa/AreaTex.h"
#include "../../third_party/smaa/SearchTex.h"
#include "d3d12_native_shaders.hpp"
#include "ground_geometry.hpp"
#include "d3d12_viewport_bones.hpp"
#include "d3d12_viewport_indices.hpp"
#include "d3d12_viewport_vertices.hpp"
#include "d3d12_viewport_playback.hpp"
#include "model_toon.hpp"
#include "mikumikustudio/adaptive_shadow.hpp"
#include "mikumikustudio/antialias.hpp"

namespace mikumikustudio {
namespace {
using Microsoft::WRL::ComPtr;
constexpr D3D12_RESOURCE_STATES kSceneIndices = D3D12_RESOURCE_STATE_INDEX_BUFFER |
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
uint64_t nextGeneration = 0;
void Check12(HRESULT hr,const char* name) {
    if(FAILED(hr)) {char text[180];sprintf_s(text,"%s: 0x%08lx",name,hr);throw std::runtime_error(text);}
}
D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER result{};result.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    result.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};return result;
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
    HWND presentationWindow=nullptr;
    HWND window=nullptr;
    RECT windowFrame{}, windowScene{};
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12DescriptorHeap> rtvs,dsvs,srvs;
    ComPtr<ID3D12RootSignature> drawRoot;
    std::array<ComPtr<ID3D12PipelineState>,60> drawPso;
    ComPtr<ID3D12RootSignature> gridRoot;
    std::array<ComPtr<ID3D12PipelineState>,5> gridPso;
    unsigned sampleIndex=0, allocatedSampleIndex=~0u;
    ComPtr<ID3D12Resource> gridVertices;
    ComPtr<ID3D12RootSignature> sortRoot;
    ComPtr<ID3D12PipelineState> sortPso;
    ComPtr<ID3D12Fence> fence;
    HANDLE event=nullptr;UINT64 sequence=0;
    unsigned width=0,height=0,displayWidth=0,displayHeight=0,rtvStep=0,srvStep=0;
    struct Frame {
        ComPtr<ID3D12Resource> display,displayCapture,color,depth,multisampleColor,resolvedDepth,sourceIndices,indices,constants,capture,sortKeys;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12GraphicsCommandList> effectList, presentList;
        std::array<ComPtr<IUnknown>, 48> retained;
        size_t retainedCount = 0;
        UINT64 done=0;bool indicesReady=false;
        std::uint64_t uploadedModelIndexRevision = 0;
        std::vector<ComPtr<ID3D12Resource>> uploads;
        void ClearRetained() noexcept {
            while (retainedCount) retained[--retainedCount].Reset();
        }
        static MmsResult MMS_CALL Retain(void* context, IUnknown* object) {
            auto& frame = *static_cast<Frame*>(context);
            if (!object) return MMS_E_ARGUMENT;
            if (frame.retainedCount == frame.retained.size()) return MMS_E_BUSY;
            frame.retained[frame.retainedCount++] = object;
            return MMS_OK;
        }
    };
    std::array<Frame,3> frames;
    struct Texture {ComPtr<IDirect3DTexture9> source;ComPtr<ID3D12Resource> gpu;};
    std::map<IDirect3DTexture9*,Texture> textures;
    struct Draw {
        unsigned first,count,textureSlot;bool alpha,edge,twoSided,additive;
        float materialAmbient[4],emissive[4],specular[4],toonColor[4];unsigned sphereMode;
        bool castsShadow, receivesShadow, shadowTwoSided;
        ID3D12Resource* diffuseTexture; bool diffuseAlpha;
        unsigned modelSlot, materialIndex;
    };
    GpuModelInput packed,one;
    std::vector<unsigned> indices;
    std::vector<Draw> draws;
    std::vector<MmsDx12ViewportMaterialV1> viewportMaterials;
    std::vector<MmsDx12ViewportMaterialIdentityV1> viewportMaterialIdentities;
    std::map<std::pair<unsigned, unsigned>, std::wstring> viewportMaterialNames;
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
        unsigned consecutivePoseChanges = 0;
        bool valid = false;
    } viewportScene;
    bool simulatedGeometry = false;
    bool viewportNeedsFrame = false;
    std::vector<unsigned char*> modelIdentity;
    std::vector<std::uint64_t> geometryStamp;
    std::uint64_t geometryRevision=0;
    unsigned lastSlot=0;
    bool captureEnabled=false;
    bool previewRetry=false;
    ViewportPreparationWorker preparationWorker;
    ViewportBonePreparation bonePreparation{preparationWorker};
    ViewportIndexPreparation indexPreparation{preparationWorker};
    ViewportVertexPreparation vertexPreparation{preparationWorker};
    ViewportPlaybackSample pendingPlaybackSample;
    bool lastSorted=false;
    gpu::Ticket lastTicket{};
    std::array<float,4> lastDepth{};
    bool pluginUsed = false;
    const uint64_t generation = ++nextGeneration;
    struct Constants {
        float wvp[16],wv[16],light[4],lightColor[4],materialAmbient[4],emissive[4],specular[4];
        float outlineViewport[4],flags[4],previousWvp[16],motionWvp[16],previousWv[16];
        float shadowProjection[16], shadowToNative[16], toonColor[4], lightSpecular[4], lighting[4];
    };
    static constexpr unsigned constantStride = (sizeof(Constants) + 255) & ~255u;
    static_assert(sizeof(Constants) == 608);
    ~Native() {
        try {WaitAll();}catch(...){}
        if (pluginUsed) plugins::RetireDx12Viewport(generation);
        swap.Reset();
        if(window)DestroyWindow(window);
        if(presentationWindow)DestroyWindow(presentationWindow);
        if(event)CloseHandle(event);
    }
    ID3D12Device* Device(){return skin.Device();}
    void Wait(UINT64 value) {
        if(!value)return;
        if(fence->GetCompletedValue()==UINT64_MAX)Check12(Device()->GetDeviceRemovedReason(),"native device removed");
        if(fence->GetCompletedValue()>=value)return;
        Check12(fence->SetEventOnCompletion(value,event),"native fence event");
        if(WaitForSingleObject(event,10000)!=WAIT_OBJECT_0)throw std::runtime_error("native graphics timeout");
    }
    void WaitAll(){for(auto& f:frames)Wait(f.done);}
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
              D3D12_STATIC_SAMPLER_DESC* samplers=nullptr,UINT samplerCount=0) {
        D3D12_ROOT_SIGNATURE_DESC d{};d.NumParameters=count;d.pParameters=parameters;
        d.NumStaticSamplers=samplerCount;d.pStaticSamplers=samplers;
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
        if(renderer.failed)
            throw std::runtime_error("native preview unavailable: the main render device failed to be created");
        if(renderer.softwareDevice)
            throw std::runtime_error("native preview unavailable: the main render device is the software rasterizer");
        if(renderer.adapterId==0)
            throw std::runtime_error("native preview unavailable: the main render device has no verified LUID");
        if(!skin.Initialize(validation,renderer.adapterId))throw std::runtime_error(skin.Error());
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 features{};
        const HRESULT options = Device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &features, sizeof(features));
        runtime_log::Trace("DX12 viewport generation=%llu adapter=%ls raytracingTier=%u optionsHr=0x%08lX",
            static_cast<unsigned long long>(generation), skin.AdapterName(),
            static_cast<unsigned>(features.RaytracingTier), options);
        Check12(Device()->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"native fence");
        event=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!event)throw std::runtime_error("native event");
        // Present the completed scene and display-pixel HUD across the full
        // frame, including letterbox margins used by the operation controls.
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
        D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=9;
        Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtvs)),"native RTV heap");
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&dsvs)),"native DSV heap");
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=30000*3+12;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        Check12(Device()->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&srvs)),"native SRV heap");
        rtvStep=Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srvStep=Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_ROOT_PARAMETER rp[6]{};rp[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,1,0,0};
        rp[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;rp[2].DescriptorTable={1,&range};
        D3D12_STATIC_SAMPLER_DESC samplers[2]{};
        for(unsigned i=0;i<2;++i){auto& s=samplers[i];s.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            s.AddressU=s.AddressV=s.AddressW=i?D3D12_TEXTURE_ADDRESS_MODE_CLAMP:D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            s.MaxLOD=D3D12_FLOAT32_MAX;s.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;s.MaxAnisotropy=1;s.ShaderRegister=i;}
        rp[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;rp[3].Descriptor.ShaderRegister=4;
        D3D12_DESCRIPTOR_RANGE shadowRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,5,0,0};
        rp[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;rp[4].DescriptorTable={1,&shadowRange};
        rp[5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;rp[5].Descriptor.ShaderRegister=6;
        Root(rp,6,drawRoot,samplers,2);
        auto vs=Compile(kNativeShader,"vs","vs_5_1"),ps=Compile(kNativeShader,"ps","ps_5_1");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=drawRoot.Get();
        p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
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
            blend.DestBlend=(i%6)>=3?D3D12_BLEND_ONE:D3D12_BLEND_INV_SRC_ALPHA;
            Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&drawPso[mode*12+i])),"native graphics PSO");}
        }
        p.SampleDesc.Count=1;p.NumRenderTargets=1;p.RTVFormats[1]=p.RTVFormats[2]=DXGI_FORMAT_UNKNOWN;
        D3D12_ROOT_PARAMETER gridParameters[2]{};
        gridParameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        gridParameters[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        gridParameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        gridParameters[1].Constants.Num32BitValues=16;
        gridParameters[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        Root(gridParameters,2,gridRoot);
        const auto gridVs=Compile(kGroundGridShader,"vs","vs_5_1");
        const auto gridPs=Compile(kGroundGridShader,"ps","ps_5_1");
        p.pRootSignature=gridRoot.Get();
        p.VS={gridVs->GetBufferPointer(),gridVs->GetBufferSize()};
        p.PS={gridPs->GetBufferPointer(),gridPs->GetBufferSize()};
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        blend.BlendEnable=FALSE;
        p.BlendState.RenderTarget[2].RenderTargetWriteMask=0;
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
    void Resize(MMDApp* app) {
        const RECT rect=app->ViewportRect();
        const RECT frame=FramePresentationRect(app);
        const auto size=viewport_render_scale::PreviewSize(app,app->viewportRender.automatic,app->viewportRender.percent);
        const unsigned w=std::max(1u,size.width),h=std::max(1u,size.height);
        if(!EqualRect(&frame,&windowFrame)||!EqualRect(&rect,&windowScene)||
            !(GetWindowLongPtrW(window,GWL_STYLE)&WS_VISIBLE)||
            !(GetWindowLongPtrW(presentationWindow,GWL_STYLE)&WS_VISIBLE)){
            if(!SetWindowPos(window,HWND_TOP,frame.left,frame.top,
                frame.right-frame.left,frame.bottom-frame.top,SWP_NOACTIVATE|SWP_SHOWWINDOW) ||
                !SetWindowPos(presentationWindow,window,frame.left,frame.top,
                frame.right-frame.left,frame.bottom-frame.top,SWP_NOACTIVATE|SWP_SHOWWINDOW))
                throw std::runtime_error("native viewport placement");
            InvalidateRect(presentationWindow,nullptr,TRUE);
            windowFrame=frame;
            windowScene=rect;
        }
        antialias::Initialize(app);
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
        if(w==width&&h==height&&dw==displayWidth&&dh==displayHeight&&sampleIndex==allocatedSampleIndex)return;WaitAll();
        allocatedSampleIndex=sampleIndex;
        aaSamples=0;
        for(auto& f:frames){f.ClearRetained();f.display.Reset();f.color.Reset();f.depth.Reset();f.multisampleColor.Reset();f.resolvedDepth.Reset();}
        Check12(swap->ResizeBuffers(3,dw,dh,DXGI_FORMAT_B8G8R8A8_UNORM,0),"native resize");
        width=w;height=h;displayWidth=dw;displayHeight=dh;
        for(unsigned i=0;i<3;++i){auto& f=frames[i];Check12(swap->GetBuffer(i,IID_PPV_ARGS(&f.display)),"native backbuffer");
            D3D12_HEAP_PROPERTIES colorHeap{};colorHeap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC colorDesc{};colorDesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            colorDesc.Width=w;colorDesc.Height=h;colorDesc.DepthOrArraySize=colorDesc.MipLevels=1;
            colorDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;colorDesc.SampleDesc.Count=1;
            colorDesc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            Check12(Device()->CreateCommittedResource(&colorHeap,D3D12_HEAP_FLAG_NONE,&colorDesc,D3D12_RESOURCE_STATE_COMMON,
                nullptr,IID_PPV_ARGS(&f.color)),"native scene color");
            auto displayRtv=rtvs->GetCPUDescriptorHandleForHeapStart();displayRtv.ptr+=(i+6)*rtvStep;
            Device()->CreateRenderTargetView(f.display.Get(),nullptr,displayRtv);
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
                d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_CLEAR_VALUE colorClear{};colorClear.Format=d.Format;colorClear.Color[3]=1;
                Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&colorClear,IID_PPV_ARGS(&f.multisampleColor)),"native multisample color");
                rtv.ptr+=3*rtvStep;Device()->CreateRenderTargetView(f.multisampleColor.Get(),nullptr,rtv);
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
        d.DepthOrArraySize=1;d.MipLevels=UINT16(levels);d.Format=format;d.SampleDesc.Count=1;
        Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&t.gpu)),"native texture");
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(levels);
        std::vector<UINT> rows(levels);std::vector<UINT64> rowBytes(levels);UINT64 total;
        Device()->GetCopyableFootprints(&d,0,levels,0,footprints.data(),rows.data(),rowBytes.data(),&total);
        ComPtr<ID3D12Resource> upload;Buffer(upload,total,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped=nullptr;D3D12_RANGE noRead{0,0};Check12(upload->Map(0,&noRead,&mapped),"native texture upload");
        struct Unmap { ID3D12Resource* resource; ~Unmap(){resource->Unmap(0,nullptr);} } unmap{upload.Get()};
        // Upload memory is optimized for sequential writes. Build the mip
        // chain in ordinary CPU memory, then copy each level to the upload heap.
        std::vector<unsigned char> previousMip, nextMip;
        if (generate) previousMip.resize(size_t(old.Width) * old.Height * 4);
        for (UINT level = 0; level < levels; ++level) {
            auto* destination = static_cast<char*>(mapped) + footprints[level].Offset;
            const auto& current = footprints[level].Footprint;
            if (generate && level) {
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
                    for (UINT c = 0; c < 4; ++c)
                        nextMip[y * pitch + x * 4 + c] = static_cast<unsigned char>((channels[c] + count / 2) / count);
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
                    if (generate) memcpy(previousMip.data() + size_t(y) * bytes, row, bytes);
                }
                if (source) source->UnlockRect(level);
            }
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=t.gpu.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;dst.SubresourceIndex=level;
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=footprints[level];
            frame.list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        }
        auto barrier=Barrier(t.gpu.Get(),D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        frame.list->ResourceBarrier(1,&barrier);
        frame.uploads.push_back(upload);return textures.emplace(source,std::move(t)).first->second.gpu.Get();
    }
    ID3D12Resource* Descriptor(IDirect3DTexture9* texture,Frame& f,unsigned slot) {
        auto* r=TextureResource(texture,f);D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.Format=r->GetDesc().Format;
        d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;d.Texture2D.MipLevels=r->GetDesc().MipLevels;
        auto handle=srvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=size_t(slot)*srvStep;Device()->CreateShaderResourceView(r,&d,handle);
        return texture ? r : nullptr;
    }
    static std::vector<ViewportModelIndices> ModelIndexSources(MMDApp& app) {
        std::array<unsigned char*, kModelSlotCount + 1> ordered{};
        std::array<unsigned, kModelSlotCount + 1> slots{};
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            auto* model = app.ModelSlot(slot);
            if (!model) continue;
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
            if (model.loadComplete)
                sources.push_back(ModelIndices(slots[order], model));
        }
        return sources;
    }

    struct GatherInputs {
        std::vector<unsigned char*> identity;
        std::vector<std::uint64_t> stamp;
        bool simulated = false;
    };

    GatherInputs DescribeGeometry(MMDApp* app) {
        GatherInputs inputs;
        auto& identity = inputs.identity;
        auto& stamp = inputs.stamp;
        auto& simulated = inputs.simulated;
        for(int i=0;i<kModelSlotCount;++i)if(auto* model=app->ModelSlot(i)){
            simulated |= pmx21::HasSoftBodies(model);
            identity.push_back(model);const auto& m=*mdl::Mdl(model);
            stamp.insert(stamp.end(),{std::uint64_t(reinterpret_cast<uintptr_t>(model)),
                std::uint64_t(reinterpret_cast<uintptr_t>(m.pmxVertices)),
                std::uint64_t(reinterpret_cast<uintptr_t>(m.rawVertices)),
                m.vertexCount,m.boneCount,m.materialCount,std::uint64_t(m.comboSelIndex),m.loadComplete});
            for(std::uint32_t j=0;j<m.morphCount;++j){std::uint32_t bits;memcpy(&bits,&mdl::Morphs(model)[j].value,4);stamp.push_back(bits);}
        }
        return inputs;
    }

    void Gather(MMDApp* app,const float world[16],Frame& f,unsigned frameSlot,
                const ViewportBonePreparation::Pose* preparedBones,
                const std::vector<ViewportModelIndices>& indexSources,
                const ViewportIndexPreparation::Topology* topology,
                GatherInputs& inputs, bool geometry, bool preparedVertices) {
        packed.bones.clear();packed.materials.clear();indices.clear();draws.clear();
        packed.parameters={0,false,false,true};
        simulatedGeometry = inputs.simulated;
        if (geometry) {
            geometryStamp = std::move(inputs.stamp);
            ++geometryRevision;
            if (preparedVertices) vertexPreparation.Publish(*app, packed.vertices);
            else packed.vertices.clear();
        }
        packed.parameters.geometryRevision=geometryRevision;
        if(inputs.identity!=modelIdentity){WaitAll();aaSamples=0;textures.clear();viewportMaterialNames.clear();modelIdentity=std::move(inputs.identity);}
        unsigned vertexBase=0;
        const bool drawOutlines = (app->PlaybackActive() || app->UsesViewportTool()) &&
                                  !app->WireframeRenderingEnabled();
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
            if (packVertices) for (auto vertex : one.vertices) {
                RebaseGpuVertex(vertex, unsigned(one.bones.size()), boneBase, materialBase);
                packed.vertices.push_back(vertex);
            }
            packed.bones.insert(packed.bones.end(),one.bones.begin(),one.bones.end());packed.materials.insert(packed.materials.end(),one.materials.begin(),one.materials.end());
            const unsigned first = topology ? topology->first[slot] : unsigned(indices.size());
            const bool pmx = source.pmx;
            if (!topology) AppendViewportModelIndices(indices, source, base);
            unsigned consumed=0;
            for(unsigned i=0;i<m.materialCount;++i){const auto& mat=mdl::Materials(model)[i];const unsigned count=unsigned(mat.faceVertexCount);
                if(count>m.indexCount-consumed||count%3)throw std::runtime_error("Native invalid material index span");
                if(draws.size()>=10000)throw std::runtime_error("Native material capacity exceeded");
                Draw draw{};draw.first=first+consumed;draw.count=count;draw.textureSlot=frameSlot*30000+unsigned(draws.size())*3;
                draw.modelSlot=unsigned(slot);draw.materialIndex=i;
                draw.alpha=mat.diffuse[3]<1||m.displayState!=0||m.postLoadFlag2!=0;bool alpha=false;
                auto* tex=FindTexture(app,mat.texturePath,&alpha);draw.alpha|=alpha;draw.diffuseAlpha=alpha;alpha=false;
                auto* sphere=FindTexture(app,mat.spherePath,&alpha);
                draw.sphereMode=pmx?mat.sphereMode:(!sphere?0:wcsstr(mat.spherePath,L".spa")?2:1);
                if(!sphere)draw.sphereMode=0;
                if(draw.sphereMode)draw.alpha|=alpha;
#if !MMD_ORIGINAL_PROFILE
                auto* toon=ResolveModelToonTexture(app,app->Renderer(),m,mat);
#else
                IDirect3DTexture9* toon=app->ToonTexture(0);
                if(mat.toonPath[0])toon=FindTexture(app,mat.toonPath);
                else if(mat.toonReference<10)toon=app->ToonTexture(mat.toonReference+1);
#endif
                draw.diffuseTexture=Descriptor(tex,f,draw.textureSlot);
                Descriptor(sphere,f,draw.textureSlot+1);Descriptor(toon,f,draw.textureSlot+2);
                std::copy_n(mat.diffuseMirror, 3, draw.materialAmbient);
                draw.materialAmbient[3] = m.displayState ? .5f : mat.diffuse[3];
                std::copy_n(mat.ambient, 3, draw.emissive);
                std::copy_n(mat.specular, 3, draw.specular);
                draw.specular[3]=mat.specularPower;
                ResolveModelToonColor(app,app->Renderer(),m,mat,draw.toonColor);
                if(pmx) {
                    const auto& add=mdl::MaterialMorphAdd(model)[i].channels;
                    const auto& mul=mdl::MaterialMorphMul(model)[i].channels;
                    for(unsigned c=0;c<3;++c)draw.toonColor[c]=draw.toonColor[c]*mul.toonTint[c]+add.toonTint[c];
                }
                draw.castsShadow=mat.diffuse[3]!=0.9800000190734863f && (!pmx || ((mat.flags&4) && !(mat.flags&0x40)));
                draw.receivesShadow=!pmx || (mat.flags&8);
                draw.shadowTwoSided=pmx?(mat.flags&1)!=0:mat.doubleSided!=0;
                draw.edge=drawOutlines && m.edgeScale>0 && m.postLoadFlag2==0 &&
                    mat.doubleSided!=0 && m.displayState==0 && (!pmx || !(mat.flags & 0xC0));
                draw.twoSided=(!pmx&&draw.materialAmbient[3]<1)||(pmx&&(mat.flags&1));draw.additive=m.postLoadFlag2!=0;
                draws.push_back(draw);consumed+=count;}
        }
    }
    uint64_t ViewportSceneRevision(const MmsDx12ViewportFrameV1_3& viewport, int timelineFrame,
                                  bool sorting, bool playback) {
        const auto& frame = viewport.lighting.geometry.base;
        auto& state = viewportScene;
        if (playback || simulatedGeometry || !frame.vertices) {
            state.valid = false;
            state.consecutivePoseChanges = 0;
            return 0;
        }
        std::array<float, 22> cameraAndLight{};
        std::copy_n(viewport.unjitteredWorldViewProjection, 16, cameraAndLight.begin());
        std::copy_n(frame.lightDirection, 3, cameraAndLight.begin() + 16);
        std::copy_n(viewport.lighting.lightColor, 3, cameraAndLight.begin() + 19);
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
            poseChanged || !sameRecords(state.materials, viewportMaterials)) {
            state.geometry = geometryRevision;
            state.timelineFrame = timelineFrame;
            state.width = frame.width;
            state.height = frame.height;
            state.sorting = sorting;
            state.cameraAndLight = cameraAndLight;
            state.bones = packed.bones;
            state.indices = indices;
            state.materials = viewportMaterials;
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
    }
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
    bool Render(MMDApp* app,const float world[16],bool nonblocking) {
        const bool prepareOnWorker = nonblocking && !LegacyMmeLoaded();
        const bool holdPlayback = prepareOnWorker && ViewportPlaybackSample::CanHold(*app);
        const auto wake = holdPlayback ? updates::PlaybackViewportWake(app) : updates::ViewportWorkWake{};
        preparationWorker.SetCompletion(wake.window ? std::function<void()>([wake] { wake.Post(); }) : nullptr);
        const bool paused = !app->PlaybackActive();
        const ViewportBonePreparation::Pose* preparedBones = nullptr;
        const bool asyncBones = prepareOnWorker && !app->state.depthDeviceEnabled &&
            (holdPlayback || (paused && app->NativePhysicsMode() != 3));
        const bool bonesReady = !asyncBones || bonePreparation.Poll(*app, preparedBones);
        Resize(app);
        const auto indexSources = ModelIndexSources(*app);
        const ViewportIndexPreparation::Topology* topology = nullptr;
        const bool indicesReady = !nonblocking || indexPreparation.Poll(indexSources, topology);
        auto scene = DescribeGeometry(app);
        const bool rebuildGeometry = scene.simulated || scene.stamp != geometryStamp || !geometryRevision;
        bool preparedVertices = false;
        bool verticesReady = true;
        if (prepareOnWorker && rebuildGeometry && (holdPlayback || (paused && !scene.simulated)))
            verticesReady = vertexPreparation.Poll(*app, indexSources, scene.stamp, preparedVertices);
        else
            vertexPreparation.DiscardCompleted();
        const bool ready = bonesReady && indicesReady && verticesReady;
        pendingPlaybackSample = holdPlayback && !ready ? ViewportPlaybackSample::Capture(*app)
                                                       : ViewportPlaybackSample{};
        if (!ready) return false;
        unsigned slot=swap->GetCurrentBackBufferIndex();auto& f=frames[slot];Wait(f.done);f.uploads.clear();
        f.ClearRetained();
        Check12(f.allocator->Reset(),"native allocator reset");Check12(f.list->Reset(f.allocator.Get(),nullptr),"native list reset");
        Gather(app,world,f,slot,preparedBones,indexSources,topology,scene,rebuildGeometry,preparedVertices);
        AaPrepare(app,f);
        PrepareHud(app,f,slot);
        const bool outlines = std::any_of(draws.begin(), draws.end(), [](const Draw& draw) { return draw.edge; });
        const auto frameDelta=static_cast<long long>(app->CurrentFrame())-aaFrame;
        if(aaSamples&&(aaLastSlot==slot || frameDelta<0 || (frameDelta>8&&!app->PlaybackActive()) ||
            aaIndices!=indices || aaBackground!=(app->state.blackBackgroundEnabled!=0) ||
            aaWireframe!=(app->WireframeRenderingEnabled()!=0) || aaOutlines!=outlines))aaSamples=0;
        aaFrame=app->CurrentFrame();aaIndices=indices;aaBackground=app->state.blackBackgroundEnabled;aaWireframe=app->WireframeRenderingEnabled();
        aaOutlines=outlines;
        const unsigned pipelineIndex=aaEnabled?4:sampleIndex;
        D3DMATRIX view{},projection{},wv{},wvp{};app->Renderer()->device->GetTransform(D3DTS_VIEW,&view);app->Renderer()->device->GetTransform(D3DTS_PROJECTION,&projection);
        auto& api=d3dx::Get();api.Load();api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(&wv),reinterpret_cast<const d3dx::D3DXMATRIXF*>(world),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&view));
        api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(&wvp),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&wv),reinterpret_cast<const d3dx::D3DXMATRIXF*>(&projection));
        gpu::Ticket ticket;const bool geometry=!packed.vertices.empty()&&!indices.empty();
        const bool sorting=static_cast<const MMDApp&>(*app).TransparentMaterialSortPrecision()!=TransparentSortPrecision::Off;
        if(geometry){if(!skin.Submit(packed.vertices,packed.bones,packed.materials,packed.parameters,ticket))throw std::runtime_error(skin.Error());
            // The sort pass writes the destination indices each frame. Keep
            // its immutable source upload while the complete model topology matches.
            const auto indexRevision = topology && topology->indices.size() == indices.size()
                ? topology->revision : 0;
            if (!indexRevision || f.uploadedModelIndexRevision != indexRevision) {
                Upload(f.sourceIndices, indices.data(), indices.size() * sizeof(indices.front()));
                f.uploadedModelIndexRevision = indexRevision;
            }
            if(Buffer(f.indices,indices.size()*4,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))f.indicesReady=false;
            if(f.indicesReady){auto b=Barrier(f.indices.Get(),kSceneIndices,D3D12_RESOURCE_STATE_COPY_DEST);f.list->ResourceBarrier(1,&b);}
            f.list->CopyBufferRegion(f.indices.Get(),0,f.sourceIndices.Get(),0,indices.size()*4);
            const auto state=sorting?SortTransparent(f,ticket,wv):D3D12_RESOURCE_STATE_COPY_DEST;
            auto b=Barrier(f.indices.Get(),state,kSceneIndices);f.list->ResourceBarrier(1,&b);f.indicesReady=true;
        }
        const bool selfShadow=(app->PlaybackActive() || app->UsesViewportTool()) &&
            app->state.selfShadowEnabled && app->SelfShadowMode()>0;
        const int shadowMode=selfShadow?app->SelfShadowMode():0;
        if(lastShadowMode!=shadowMode){aaSamples=0;lastShadowMode=shadowMode;}
        PrepareShadow(app,f,slot,ticket,geometry && selfShadow);
        auto& aa=aaFrames[slot];
        auto& previous=aaFrames[aaSamples?aaLastSlot:slot];
        const bool motionValid=aaEnabled&&aaSamples&&geometry&&previous.vertexCount==ticket.count&&previous.vertices;
        const D3DMATRIX motionWvp=wvp;
        aa.jitter[0]=aa.jitter[1]=0;
        if(aaEnabled&&AaTemporalMode(aaAlgorithm)) {
            const auto halton=[](unsigned n,unsigned base){float value=0,weight=1;while(n){weight/=base;value+=weight*(n%base);n/=base;}return value;};
            const bool taa=aaAlgorithm==antialias::Algorithm::Taa;
            const float phase=aaSamples%2?-.25f:.25f;
            aa.jitter[0]=(taa?halton(aaSamples%8+1,2)-.5f:phase)/width;
            aa.jitter[1]=(taa?halton(aaSamples%8+1,3)-.5f:phase)/height;
            for(int i=0;i<4;++i){wvp.m[i][0]+=2*aa.jitter[0]*wvp.m[i][3];wvp.m[i][1]-=2*aa.jitter[1]*wvp.m[i][3];}
        }
        auto b=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);f.list->ResourceBarrier(1,&b);
        auto rtv=rtvs->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=(slot+(sampleIndex?3:0))*rtvStep;
        auto dsv=dsvs->GetCPUDescriptorHandleForHeapStart();dsv.ptr+=slot*Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        float c=app->state.blackBackgroundEnabled?0.f:1.f;float clear[4]={c,c,c,1};f.list->ClearRenderTargetView(rtv,clear,0,nullptr);
        f.list->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);if(aaEnabled) {
            D3D12_RESOURCE_BARRIER aaTargets[]={
                Barrier(aa.motion.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET),
                Barrier(aa.outlineMask.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET)};
            f.list->ResourceBarrier(2,aaTargets);
            const auto motionRtv=AaRtv(aa.motion.Get(),slot*16+15);
            const auto outlineRtv=AaRtv(aa.outlineMask.Get(),slot*16+14);
            const float zero[4]{};
            f.list->ClearRenderTargetView(motionRtv,zero,0,nullptr);
            f.list->ClearRenderTargetView(outlineRtv,zero,0,nullptr);
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[]={rtv,motionRtv,outlineRtv};f.list->OMSetRenderTargets(3,targets,FALSE,&dsv);
        }else f.list->OMSetRenderTargets(1,&rtv,FALSE,&dsv);
        D3D12_VIEWPORT vp{0,0,float(width),float(height),0,1};D3D12_RECT rect{0,0,LONG(width),LONG(height)};f.list->RSSetViewports(1,&vp);f.list->RSSetScissorRects(1,&rect);
        if(app->GroundGridEnabled()){
            f.list->SetPipelineState(gridPso[pipelineIndex].Get());
            f.list->SetGraphicsRootSignature(gridRoot.Get());
            f.list->SetGraphicsRootShaderResourceView(0,gridVertices->GetGPUVirtualAddress());
            f.list->SetGraphicsRoot32BitConstants(1,16,&wvp,0);
            f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
            f.list->DrawInstanced(static_cast<UINT>(kGroundGrid.size()),1,0,0);
        }
        if(geometry){std::vector<unsigned char> constants(draws.size()*2*constantStride);Constants value{};memcpy(value.wvp,&wvp,64);memcpy(value.wv,&wv,64);
            std::copy_n(app->LightDirection(), 3, value.light);
            std::copy_n(&app->SceneLight().Ambient.r, 3, value.lightColor);
            std::copy_n(&app->SceneLight().Specular.r, 3, value.lightSpecular);
            memcpy(value.shadowProjection,shadowProjection.data(),64);
            memcpy(value.shadowToNative,shadowToNative.data(),64);
            value.lighting[0]=selfShadow?1.f:0.f;
            value.lighting[2]=app->SelfShadowMode()==2?1.f:0.f;
            value.outlineViewport[0]=width*.5f;value.outlineViewport[1]=height*.5f;
            value.flags[3]=aaEnabled?1.f:0.f;
            for(unsigned i=0;i<draws.size();++i){auto& d=draws[i];memcpy(value.materialAmbient,d.materialAmbient,16);memcpy(value.emissive,d.emissive,16);memcpy(value.specular,d.specular,16);
                memcpy(value.toonColor,d.toonColor,16);value.lighting[1]=d.receivesShadow?1.f:0.f;
                value.flags[0]=0;value.flags[1]=float(d.sphereMode);value.flags[2]=motionValid?1.f:0.f;
                memcpy(value.previousWvp,motionValid?&previous.camera:&motionWvp,64);memcpy(value.motionWvp,&motionWvp,64);
                memcpy(value.previousWv,motionValid?&previous.view:&wv,64);
                memcpy(constants.data()+i*2*constantStride,&value,sizeof value);value.flags[0]=1;memcpy(constants.data()+i*2*constantStride+constantStride,&value,sizeof value);}
            Upload(f.constants,constants.data(),constants.size());ID3D12DescriptorHeap* heaps[]={srvs.Get()};f.list->SetDescriptorHeaps(1,heaps);
            f.list->SetGraphicsRootSignature(drawRoot.Get());f.list->SetGraphicsRootShaderResourceView(0,skin.OutputResource(ticket)->GetGPUVirtualAddress());
            BindShadow(f,slot);
            f.list->SetGraphicsRootShaderResourceView(3,(motionValid?previous.vertices.Get():skin.OutputResource(ticket))->GetGPUVirtualAddress());
            D3D12_INDEX_BUFFER_VIEW ib{f.indices->GetGPUVirtualAddress(),UINT(indices.size()*4),DXGI_FORMAT_R32_UINT};f.list->IASetIndexBuffer(&ib);f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            for(unsigned pass=0;pass<3;++pass)for(unsigned i=0;i<draws.size();++i){auto& d=draws[i];if(!d.count||d.materialAmbient[3]<=0)continue;
                if(pass<2&&d.alpha!=(pass==1))continue;if(pass==2&&!d.edge)continue;
                unsigned pso=pass==2?2:(d.twoSided?1:0)+(d.additive?3:0);
                if(app->WireframeRenderingEnabled())pso+=6;
                f.list->SetPipelineState(drawPso[pipelineIndex*12+pso].Get());
                f.list->SetGraphicsRootConstantBufferView(1,f.constants->GetGPUVirtualAddress()+i*2*constantStride+(pass==2?constantStride:0));
                auto srv=srvs->GetGPUDescriptorHandleForHeapStart();srv.ptr+=size_t(d.textureSlot)*srvStep;f.list->SetGraphicsRootDescriptorTable(2,srv);
                f.list->DrawIndexedInstanced(d.count,1,d.first,0,0);}
        }
        if(aaEnabled) {
            D3D12_RESOURCE_BARRIER aaTargets[]={
                Barrier(aa.motion.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                Barrier(aa.outlineMask.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
            f.list->ResourceBarrier(2,aaTargets);
            if(geometry) {
                const bool fresh=Buffer(aa.vertices,UINT64(ticket.count)*sizeof(gpu::Output),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
                const auto source=skin.OutputResource(ticket);
                auto src=Barrier(source,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);f.list->ResourceBarrier(1,&src);
                if(!fresh){auto dst=Barrier(aa.vertices.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);f.list->ResourceBarrier(1,&dst);}
                f.list->CopyBufferRegion(aa.vertices.Get(),0,source,0,UINT64(ticket.count)*sizeof(gpu::Output));
                std::swap(src.Transition.StateBefore,src.Transition.StateAfter);f.list->ResourceBarrier(1,&src);
                auto dst=Barrier(aa.vertices.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);f.list->ResourceBarrier(1,&dst);
                aa.vertexCount=ticket.count;aa.camera=motionWvp;aa.view=wv;
            }else aa.vertexCount=0;
        }
        if(sampleIndex) {
            D3D12_RESOURCE_BARRIER resolve[]={Barrier(f.multisampleColor.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            f.list->ResourceBarrier(2,resolve);
            f.list->ResolveSubresource(f.color.Get(),0,f.multisampleColor.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
            for(auto& transition:resolve)std::swap(transition.Transition.StateBefore,transition.Transition.StateAfter);
            f.list->ResourceBarrier(2,resolve);
            rtv.ptr-=3*rtvStep;
        }
        ID3D12CommandList* lists[3] = {f.list.Get()};
        UINT listCount = 1;
        auto* present = f.list.Get();
        viewportNeedsFrame = false;
        if (plugins::HasDx12ViewportPass()) {
            auto* pluginDepth=ResolvePluginDepth(f,slot);
            Check12(f.list->Close(), "native scene close");
            OpenList(f, f.effectList);
            MmsDx12ViewportFrameV1_4 projectViewport{};
            auto& viewport = projectViewport.accumulation;
            auto& lighting = viewport.lighting;
            auto& extended = lighting.geometry;
            auto& frame = extended.base;
            frame.h = {sizeof(projectViewport), 1, MMS_DX12_VIEWPORT_PROJECT_PREVIEW_MINOR};
            frame.deviceGeneration = generation;
            frame.slot = slot; frame.width = width; frame.height = height;
            frame.device = Device(); frame.commands = f.effectList.Get();
            frame.color = f.color.Get(); frame.depth = pluginDepth; frame.colorRtv = rtv;
            if (geometry) {
                frame.vertices = skin.OutputResource(ticket);
                frame.indices = f.indices.Get();
                frame.vertexCount = ticket.count; frame.vertexStride = sizeof(gpu::Output);
                frame.indexCount = static_cast<uint32_t>(indices.size());
                viewportMaterials.clear();
                viewportMaterialIdentities.clear();
                viewportMaterials.reserve(draws.size());
                viewportMaterialIdentities.reserve(draws.size());
                for (const auto& draw : draws) {
                    if (!draw.count) continue;
                    MmsDx12ViewportMaterialV1 material{};
                    material.firstIndex = draw.first;
                    material.indexCount = draw.count;
                    material.flags = draw.diffuseAlpha ? MMS_DX12_VIEWPORT_MATERIAL_ALPHA : 0u;
                    std::copy_n(draw.materialAmbient, 4, material.diffuse);
                    material.diffuseTexture = draw.diffuseTexture;
                    viewportMaterials.push_back(material);
                    const auto& model = *mdl::Mdl(app->ModelSlot(draw.modelSlot));
                    const auto key = std::make_pair(draw.modelSlot, draw.materialIndex);
                    auto name = viewportMaterialNames.find(key);
                    if (name == viewportMaterialNames.end())
                        name = viewportMaterialNames.emplace(key, text_encoding::MaterialName(model, draw.materialIndex, false)).first;
                    viewportMaterialIdentities.push_back({model.path, name->second.c_str(), draw.modelSlot, draw.materialIndex});
                }
                extended.materials = viewportMaterials.data();
                extended.materialCount = static_cast<uint32_t>(viewportMaterials.size());
                projectViewport.materialIdentities = viewportMaterialIdentities.data();
                extended.normalOffset = offsetof(gpu::Output, normal);
                extended.uvOffset = offsetof(gpu::Output, uv);
            }
            memcpy(frame.worldViewProjection, &wvp, sizeof(frame.worldViewProjection));
            memcpy(frame.lightDirection, app->LightDirection(), sizeof(frame.lightDirection));
            std::copy_n(&app->SceneLight().Ambient.r, 3, lighting.lightColor);
            frame.projectPath = app->EnvFileName();
            frame.lifetime = &f; frame.retain = Frame::Retain;
            std::memcpy(viewport.unjitteredWorldViewProjection, &motionWvp, sizeof(motionWvp));
            viewport.sceneRevision = ViewportSceneRevision(viewport, app->CurrentFrame(), sorting,
                                                           app->PlaybackActive() || captureEnabled);
            uint32_t requestNextFrame = 0;
            viewport.requestNextFrame = &requestNextFrame;
            pluginUsed = true;
            const auto result = plugins::RecordDx12ViewportPass(frame);
            const auto closed = f.effectList->Close();
            if (result == MMS_OK && SUCCEEDED(closed)) {
                lists[listCount++] = f.effectList.Get();
                viewportNeedsFrame = viewport.sceneRevision != 0 && requestNextFrame != 0 &&
                    viewportScene.consecutivePoseChanges < 2;
            } else {
                viewportScene.valid = false;
            }
            if (FAILED(closed)) {
                runtime_log::Write("DX12 viewport pass discarded: command list close hr=0x%08lX", closed);
                f.effectList.Reset();
            }
            OpenList(f, f.presentList);
            present = f.presentList.Get();
            lists[listCount++] = present;
        } else {
            viewportScene.valid = false;
        }
        AaFinish(present,slot);
        DrawHud(present,f,slot);
        if(captureEnabled){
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
        Check12(present->Close(),"native close");skin.Queue()->ExecuteCommandLists(listCount,lists);
        const bool retained = !geometry || skin.RetainForQueuedGraphics(ticket);
        Check12(skin.Queue()->Signal(fence.Get(),++sequence),"native signal");f.done=sequence;
        if(!retained)throw std::runtime_error(skin.Error());
        lastSlot=slot;
        lastTicket=ticket;
        lastSorted=sorting;
        lastDepth={wv._13,wv._23,wv._33,wv._43};
        const HRESULT hr = swap->Present(0, nonblocking ? DXGI_PRESENT_DO_NOT_WAIT : 0);
        if (nonblocking && hr == DXGI_ERROR_WAS_STILL_DRAWING) return false;
        Check12(hr, "native present");
        return true;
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
std::unique_ptr<Native> native;
std::string status="disabled";

bool MmeAllowsNativeViewport(MMDApp* app) {
    // MME owns the legacy viewport while its effects are enabled, including
    // on D3D9On12. A requested native pass can take over when effects are off.
    return !LegacyMmeLoaded() || (plugins::HasDx12ViewportPass() && LegacyMmeEffectsDisabled(app));
}
}
void EnableD3D12Native(bool value,bool validation){enabled=value;validationEnabled=validation;if(!value)ShutdownD3D12Native();status=value?"requested":"disabled";}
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
void ShutdownD3D12Native(){native.reset();}
bool D3D12NativeEligible(MMDApp* app) {
    if(!enabled || !app || !FrameViewportRenderable(app) || !MmeAllowsNativeViewport(app) || legacy_mmd_plugin::RequiresD3D9Rendering() ||
        app->RecordingWindow() || app->FloatingWindow() || app->FullscreenMode() || mmv4mms::Active() ||
        TransparentExportActive(app) || NativeBakePreviewActive() || deformed_mesh_capture::Active() ||
        native_mesh::BakeCaptureActive() || !mesh_bake_cache::Empty())return false;
    for(int i=0;i<255;++i)if(app->AccessorySlot(i))return false;
    return true;
}
bool D3D12NativeNeedsFrame() {
    return !native || (native->aaEnabled && Native::AaTemporalMode(native->aaAlgorithm) &&
        native->aaSamples<(native->aaAlgorithm==antialias::Algorithm::Taa?8u:2u));
}
bool D3D12ViewportPassNeedsFrame() {
    return native && native->viewportNeedsFrame && plugins::HasDx12ViewportPass();
}
bool D3D12ViewportNeedsRetry() {
    return native && native->previewRetry;
}
bool D3D12PlaybackSampleHeld(MMDApp* app) {
    return native && native->pendingPlaybackSample.Matches(app) && D3D12NativeEligible(app);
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
    if(!enabled || !FrameViewportRenderable(app))return Result::Unavailable;
    try {
        const auto fallback=[&](const char* reason) {
            native.reset();
            status=reason;
            return Result::Unavailable;
        };
        if(!MmeAllowsNativeViewport(app))return fallback("Legacy MME viewport active");
        if(legacy_mmd_plugin::RequiresD3D9Rendering())return fallback("D3D9 fallback: original Effekseer");
        if(app->RecordingWindow()||app->FloatingWindow()||app->FullscreenMode())
            return fallback("D3D9 fallback: recording/floating/fullscreen");
        for(int i=0;i<255;++i)if(app->AccessorySlot(i))
            return fallback("D3D9 fallback: accessories");
        if(!native){native=std::make_unique<Native>();native->Initialize(app->MainWindow(),validationEnabled);}
        const bool nonblocking = interactive && !native->captureEnabled;
        if (nonblocking && DeferBusyD3D12Viewport()) return Result::Deferred;
        const bool presented = native->Render(app, world, nonblocking);
        native->previewRetry = !presented;
        status = "D3D12 native active";
        return presented ? Result::Presented : Result::Deferred;
    }catch(const std::exception& e){status=e.what();runtime_log::Write("D3D12 native fallback: %s",status.c_str());native.reset();enabled=false;return Result::Unavailable;}
}
bool RenderD3D12Native(MMDApp* app,const float world[16]) {
    return RenderD3D12Viewport(app, world, false) == D3D12ViewportResult::Presented;
}
}
#else
namespace mikumikustudio {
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
void ShutdownD3D12Native() {}
bool ValidateD3D12Native(const wchar_t*) {return false;}
const char* D3D12NativeStatus() {return status;}
bool WaitD3D12Native() {return false;}
}
#endif
