// Members of Native. Reuse the same licensed FXAA/SMAA and temporal rejection
// shaders as the DX9 compositor; only bindings and shader profiles differ.
struct AaFrame {
    ComPtr<ID3D12Resource> source, edges, weights, spatial, resolved, motion;
    ComPtr<ID3D12Resource> outlineMask, softenedScene;
    gpu::Ticket vertexTicket{};
    D3DMATRIX camera{},view{};
    unsigned vertexCount=0;
    float jitter[2]{};
};
std::array<AaFrame,3> aaFrames;
ComPtr<ID3D12DescriptorHeap> aaSrvs, aaRtvs;
ComPtr<ID3D12RootSignature> aaRoot;
ComPtr<ID3D12PipelineState> aaCopy, aaCopyArray, aaOutlineOver, aaFxaa, aaTemporal;
std::array<std::array<ComPtr<ID3D12PipelineState>,4>,4> aaSmaa;
ComPtr<ID3D12Resource> aaArea, aaSearch;
unsigned aaWidth=0,aaHeight=0,aaSamples=0,aaLastSlot=0;
antialias::Algorithm aaAlgorithm=antialias::Algorithm::Count;
bool aaSilhouetteHull = false;
bool aaEnabled=false;
ViewportFrameTime aaTime{};
std::uint64_t aaIndexRevision = 0;
bool aaBackground=false,aaWireframe=false,aaOutlines=false;
ComPtr<ID3D12RootSignature> depthResolveRoot;
ComPtr<ID3DBlob> depthResolveVs;
ComPtr<ID3D12PipelineState> depthResolvePso, depthCopyPso;
ComPtr<ID3D12DescriptorHeap> depthResolveSrvs;
ComPtr<ID3D12RootSignature> namedLayerRoot;
ComPtr<ID3D12PipelineState> namedLayerPso;
ComPtr<ID3D12DescriptorHeap> namedLayerSrvs;

// The viewport callbacks and script-supplied attachments use single-sample views.
D3D12_CPU_DESCRIPTOR_HANDLE SingleSampleDepthView(Frame& frame, unsigned slot) {
    auto dsv=dsvs->GetCPUDescriptorHandleForHeapStart();dsv.ptr+=(slot+6)*Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    if(!frame.resolvedDepth) {
        auto desc=frame.depth->GetDesc();desc.SampleDesc.Count=1;desc.SampleDesc.Quality=0;desc.Alignment=0;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        D3D12_CLEAR_VALUE clear{};clear.Format=DXGI_FORMAT_D32_FLOAT;clear.DepthStencil.Depth=1;
        Check12(Device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,&clear,IID_PPV_ARGS(&frame.resolvedDepth)),"native resolved depth");
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};view.Format=DXGI_FORMAT_D32_FLOAT;view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        Device()->CreateDepthStencilView(frame.resolvedDepth.Get(),&view,dsv);
    }
    return dsv;
}

// Viewport/postprocess ABI v1 exposes a single-sample R32_TYPELESS depth texture,
// even with MSAA, stencil depth (R32G8X24_TYPELESS), or redirected MME scene targets.
ID3D12Resource* ResolvePluginDepth(ID3D12GraphicsCommandList* list, Frame& frame, unsigned slot, const MmsDx12GeometrySurfaceV1& source) {
    if (!source.resource) return frame.depth.Get();
    const auto srcDesc = source.resource->GetDesc();
    const bool isMsaa = srcDesc.SampleDesc.Count > 1;
    const bool isR32Single = !isMsaa &&
        (srcDesc.Format == DXGI_FORMAT_R32_TYPELESS || srcDesc.Format == DXGI_FORMAT_D32_FLOAT) &&
        srcDesc.Width == width && srcDesc.Height == height;
    if (isR32Single) return source.resource;
    if (!list || (srcDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) return nullptr;
    if (!depthResolveRoot) {
        D3D12_ROOT_PARAMETER parameter{};D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0};
        parameter.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;parameter.DescriptorTable={1,&range};
        Root(&parameter,1,depthResolveRoot);
    }
    if (!depthResolveSrvs) {
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.NumDescriptors=3;heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        Check12(Device()->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&depthResolveSrvs)),"native depth resolve SRVs");
    }

    // Use the actual source, including redirected surfaces. Compile only
    // the shader needed for this resource and share the full-screen VS.
    auto& pipeline = isMsaa ? depthResolvePso : depthCopyPso;
    if (!pipeline) {
        if (!depthResolveVs) {
            constexpr char vertex[] = R"(
float4 vs(uint id:SV_VertexID):SV_Position {return float4(float2((id<<1)&2,id&2)*float2(2,-2)+float2(-1,1),0,1);}
)";
            depthResolveVs = Compile(vertex, "vs", "vs_5_1");
        }
        constexpr char msaaShader[] = R"(
Texture2DMS<float> source:register(t0);
float ps(float4 position:SV_Position):SV_Depth {
    uint w,h,samples;source.GetDimensions(w,h,samples);float depth=1;
    for(uint i=0;i<samples;++i)depth=min(depth,source.Load(int2(position.xy),i));return depth;
})";
        constexpr char singleShader[] = R"(
Texture2D<float> source:register(t0);
float ps(float4 position:SV_Position):SV_Depth {
    uint w,h;source.GetDimensions(w,h);
    int2 xy=clamp(int2(position.xy),int2(0,0),int2(int(w)-1,int(h)-1));
    return source.Load(int3(xy,0));
})";
        const auto& vs = depthResolveVs;
        const auto ps = Compile(isMsaa ? msaaShader : singleShader, "ps", "ps_5_1");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=depthResolveRoot.Get();
        p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;p.RasterizerState.DepthClipEnable=TRUE;
        p.SampleMask=UINT_MAX;p.SampleDesc.Count=1;p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.DSVFormat=DXGI_FORMAT_D32_FLOAT;p.DepthStencilState.DepthEnable=TRUE;
        p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        p.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};p.DepthStencilState.BackFace=p.DepthStencilState.FrontFace;
        auto& blend=p.BlendState.RenderTarget[0];blend.SrcBlend=blend.SrcBlendAlpha=D3D12_BLEND_ONE;
        blend.DestBlend=blend.DestBlendAlpha=D3D12_BLEND_ZERO;blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;blend.LogicOp=D3D12_LOGIC_OP_NOOP;
        Check12(Device()->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pipeline)), "native viewport depth pipeline");
    }
    const auto dsv = SingleSampleDepthView(frame, slot);
    auto cpu=depthResolveSrvs->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=slot*srvStep;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    const auto depthFormat = source.format != DXGI_FORMAT_UNKNOWN ? source.format : srcDesc.Format;
    srv.Format=mms::dx12::GetDepthFormats(depthFormat).srv;
    srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (isMsaa) {
        srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DMS;
    } else {
        srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels=1;
    }
    Device()->CreateShaderResourceView(source.resource,&srv,cpu);
    auto barrier=Barrier(source.resource,D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);list->ResourceBarrier(1,&barrier);
    ID3D12DescriptorHeap* heap=depthResolveSrvs.Get();list->SetDescriptorHeaps(1,&heap);
    list->SetGraphicsRootSignature(depthResolveRoot.Get());list->SetPipelineState(pipeline.Get());
    auto gpu=depthResolveSrvs->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=slot*srvStep;list->SetGraphicsRootDescriptorTable(0,gpu);
    SetScriptViewport(list, width, height);
    list->OMSetRenderTargets(0,nullptr,FALSE,&dsv);list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);list->DrawInstanced(3,1,0,0);
    std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);list->ResourceBarrier(1,&barrier);
    frame.resolvedDepthSerial = frame.renderSerial;
    return frame.resolvedDepth.Get();
}

static bool AaPost(antialias::Algorithm a) { return a>=antialias::Algorithm::Fxaa && a<antialias::Algorithm::Count; }
static bool AaTemporalMode(antialias::Algorithm a) {
    return a==antialias::Algorithm::Taa || a==antialias::Algorithm::SmaaT2xStandard || a==antialias::Algorithm::SmaaT2xEnhanced;
}
static void ReplaceShader(std::string& s,const std::string& from,const std::string& to) {
    size_t at=0;while((at=s.find(from,at))!=std::string::npos){s.replace(at,from.size(),to);at+=to.size();}
}
static std::string ModernShader(const char* original) {
    std::string s=original;
    static const std::regex constant(R"(float4\s+(\w+)\s*:\s*register\(c(\d+)\)\s*;)");
    static const std::regex sampler(R"(register\(s(\d+)\))");
    s=std::regex_replace(s,constant,"\n#define $1 aaConstants[$2]\n");
    s=std::regex_replace(s,sampler,"register(t$1)");
    ReplaceShader(s,": COLOR0",": SV_Target0");
    ReplaceShader(s,"tex2D(motion,","aaPoint(motion,");
    ReplaceShader(s,"tex2D(previousDepth,","aaPoint(previousDepth,");
    ReplaceShader(s,"tex2D(smaaPreviousDepth,","aaPoint(smaaPreviousDepth,");
    ReplaceShader(s,"tex2D(smaaSearch,","aaPoint(smaaSearch,");
    return std::string(R"(
cbuffer NativeAA : register(b0) { float4 aaConstants[6]; }
SamplerState aaLinear : register(s0);
SamplerState aaNearest : register(s1);
#define sampler2D Texture2D
#define tex2D(t,uv) t.SampleLevel(aaLinear,uv,0)
#define tex2Dlod(t,uv) t.SampleLevel(aaLinear,(uv).xy,(uv).w)
#define tex2Dgrad(t,uv,dx,dy) t.SampleGrad(aaLinear,uv,dx,dy)
float4 aaPoint(Texture2D t,float2 uv) {return t.SampleLevel(aaNearest,uv,0);}
)")+s;
}
inline static constexpr char aaQuad[]=R"(
struct Quad {float2 uv:TEXCOORD0;float4 position:SV_Position;};
Quad vs(uint id:SV_VertexID) {
    Quad o;o.uv=float2((id<<1)&2,id&2);o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;
}
Texture2D image:register(t0);SamplerState linearClamp:register(s0);
float4 copy(float2 uv:TEXCOORD0):SV_Target0{return image.SampleLevel(linearClamp,uv,0);}
)";
inline static constexpr char aaArrayCopyShader[]=R"(
Texture2DArray image : register(t0);
SamplerState linearClamp : register(s0);
float4 copyFace(float2 uv : TEXCOORD0) : SV_Target0 {
    return image.SampleLevel(linearClamp, float3(uv, 0), 0);
}
)";
// Only the bytecode is device-independent. Keep PSOs with their renderer.
static ID3DBlob* FullscreenVertexShader() {
    static const auto code = Compile(aaQuad, "vs", "vs_5_1");
    return code.Get();
}
void QuadPipeline(ComPtr<ID3D12PipelineState>& pipeline, ID3D12RootSignature* signature,
                  const char* shader, const char* entry, bool premultiplied = false,
                  DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SAMPLE_DESC samples = {1, 0}) {
    if(pipeline)return;
    auto* vs = FullscreenVertexShader();
    const auto ps = Compile(shader,entry,"ps_5_1");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=signature;
    p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
    p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable=TRUE;p.SampleMask=UINT_MAX;p.SampleDesc=samples;
    p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;p.NumRenderTargets=1;
    p.RTVFormats[0]=format;p.BlendState.RenderTarget[0].RenderTargetWriteMask=15;
    auto& blend=p.BlendState.RenderTarget[0];blend.SrcBlend=blend.SrcBlendAlpha=D3D12_BLEND_ONE;
    blend.DestBlend=blend.DestBlendAlpha=D3D12_BLEND_ZERO;blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
    blend.LogicOp=D3D12_LOGIC_OP_NOOP;
    if (premultiplied) {
        blend.BlendEnable = TRUE;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    }
    p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    p.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
    p.DepthStencilState.BackFace=p.DepthStencilState.FrontFace;
    const HRESULT result=Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&pipeline));
    if(FAILED(result)) {
        ComPtr<ID3D12InfoQueue> diagnostics;
        if(SUCCEEDED(Device()->QueryInterface(IID_PPV_ARGS(&diagnostics)))&&diagnostics->GetNumStoredMessages()) {
            const auto index=diagnostics->GetNumStoredMessages()-1;SIZE_T size=0;diagnostics->GetMessage(index,nullptr,&size);
            std::vector<unsigned char> bytes(size);auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
            if(SUCCEEDED(diagnostics->GetMessage(index,message,&size)))throw std::runtime_error(std::string("Native quad ")+entry+": "+message->pDescription);
        }
    }
    Check12(result,"native fullscreen pipeline");
}
void AaPipeline(ComPtr<ID3D12PipelineState>& pipeline,const char* shader,const char* entry) {
    QuadPipeline(pipeline, aaRoot.Get(), shader, entry);
}
void AaTexture(ComPtr<ID3D12Resource>& texture,DXGI_FORMAT format,unsigned w,unsigned h) {
    D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;
    d.DepthOrArraySize=1;d.MipLevels=1;d.Format=format;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    Check12(Device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&texture)),"native antialias texture");
}
D3D12_CPU_DESCRIPTOR_HANDLE AaRtv(ID3D12Resource* texture,unsigned index) {
    auto handle=aaRtvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=index*rtvStep;
    Device()->CreateRenderTargetView(texture,nullptr,handle);return handle;
}
void AaLookup(ComPtr<ID3D12Resource>& texture,Frame& frame,const antialias::SmaaTable& table) {
    if(texture)return;
    const auto& [w,h,channels,bytes]=table;
    AaTexture(texture,DXGI_FORMAT_B8G8R8A8_UNORM,w,h);
    const auto desc=texture->GetDesc();D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 total;
    Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&total);
    ComPtr<ID3D12Resource> upload;Buffer(upload,total,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    void* data;D3D12_RANGE empty{0,0};Check12(upload->Map(0,&empty,&data),"native SMAA lookup upload");
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
        const auto* value=bytes+(y*w+x)*channels;
        reinterpret_cast<DWORD*>(static_cast<char*>(data)+footprint.Offset+y*footprint.Footprint.RowPitch)[x]=
            0xff000000u|(unsigned(value[0])<<16)|(unsigned(channels==2?value[1]:value[0])<<8);
    }
    upload->Unmap(0,nullptr);
    auto barrier=Barrier(texture.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);frame.list->ResourceBarrier(1,&barrier);
    D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=texture.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=footprint;
    frame.list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
    std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);frame.list->ResourceBarrier(1,&barrier);frame.uploads.push_back(upload);
}
void QuadRoot(D3D12_ROOT_PARAMETER (&parameters)[2], ComPtr<ID3D12RootSignature>& signature) {
    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    for (UINT i = 0; i < 2; ++i) {
        auto& sampler = samplers[i];
        sampler.Filter = i ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.ShaderRegister = i;
    }
    Root(parameters, 2, signature, samplers, 2);
}
void EnsureAaBindings() {
    if (!aaRoot) {
        D3D12_ROOT_PARAMETER parameters[2]{};D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,6,0,0,0};
        parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;parameters[0].DescriptorTable={1,&range};
        parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameters[1].Constants.Num32BitValues=24;
        QuadRoot(parameters, aaRoot);
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=3*64;heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        Check12(Device()->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&aaSrvs)),"native antialias SRVs");
    }
}
void AaPrepare(MMDApp* app,Frame& frame) {
    const auto& settings = app->antialiasing;
    const bool post = settings.enabled && AaPost(settings.algorithm);
    const bool silhouetteHull = settings.silhouetteHullEnabled;
    if (aaAlgorithm != settings.algorithm || aaEnabled != post ||
        aaSilhouetteHull != silhouetteHull) {
        aaSamples = 0;
        aaAlgorithm = settings.algorithm;
        aaEnabled = post;
        aaSilhouetteHull = silhouetteHull;
    }
    if(!post)return;
    EnsureAaBindings();
    if(!aaRtvs) {
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;heap.NumDescriptors=3*16;
        Check12(Device()->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&aaRtvs)),"native antialias RTVs");
    }
    if(aaWidth!=width || aaHeight!=height) {
        WaitAll();aaSamples=0;aaWidth=width;aaHeight=height;
        for(auto& f:aaFrames) {
            for(auto* texture:{std::addressof(f.source),std::addressof(f.edges),std::addressof(f.weights),std::addressof(f.spatial),std::addressof(f.resolved),std::addressof(f.softenedScene)})
                AaTexture(*texture,DXGI_FORMAT_B8G8R8A8_UNORM,width,height);
            AaTexture(f.motion,DXGI_FORMAT_R32G32B32A32_FLOAT,width,height);
            AaTexture(f.outlineMask,DXGI_FORMAT_R8_UNORM,width,height);
        }
    }
    if(!aaFxaa)AaPipeline(aaFxaa,ModernShader(antialias::kFxaaShader).c_str(),"fxaa");
    if(aaAlgorithm==antialias::Algorithm::Fxaa || aaAlgorithm==antialias::Algorithm::Taa) {
        if(aaAlgorithm==antialias::Algorithm::Taa)AaPipeline(aaTemporal,ModernShader(antialias::kShader).c_str(),"temporal");
    } else {
        const bool temporal=AaTemporalMode(aaAlgorithm);
        const bool enhanced=aaAlgorithm==antialias::Algorithm::Smaa || aaAlgorithm==antialias::Algorithm::SmaaT2xEnhanced;
        const unsigned preset=unsigned(enhanced)+2*unsigned(temporal);
        const auto shader=std::string(enhanced?"#define MMS_SMAA_ENHANCED 1\n":"#define MMS_SMAA_ENHANCED 0\n")+
            (temporal?"#define MMS_SMAA_TEMPORAL 1\n":"#define MMS_SMAA_TEMPORAL 0\n")+ModernShader(antialias::kSmaaShader);
        const char* entries[]={"smaaEdges","smaaWeights","smaaResolve","smaaTemporal"};
        for(unsigned i=0;i<(temporal?4u:3u);++i)AaPipeline(aaSmaa[preset][i],shader.c_str(),entries[i]);
        if(temporal) {
            const auto spatialShader=std::string(enhanced?"#define MMS_SMAA_ENHANCED 1\n":"#define MMS_SMAA_ENHANCED 0\n")+
                "#define MMS_SMAA_TEMPORAL 0\n"+ModernShader(antialias::kSmaaShader);
            for(unsigned i=0;i<3u;++i)AaPipeline(aaSmaa[unsigned(enhanced)][i],spatialShader.c_str(),entries[i]);
        }
        AaLookup(aaArea,frame,antialias::kSmaaArea);
        AaLookup(aaSearch,frame,antialias::kSmaaSearch);
    }
}
void AaDraw(ID3D12GraphicsCommandList* list,unsigned slot,unsigned pass,ID3D12Resource* output,
    ID3D12PipelineState* pipeline,const std::array<ID3D12Resource*,6>& input,const float* constants) {
    const D3D12_VIEWPORT viewport{0,0,float(width),float(height),0,1};const D3D12_RECT rect{0,0,LONG(width),LONG(height)};
    list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&rect);
    auto cpu=aaSrvs->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=(slot*64+pass*6)*srvStep;
    for(auto* resource:input) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.Format=resource->GetDesc().Format;d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;d.Texture2D.MipLevels=1;
        Device()->CreateShaderResourceView(resource,&d,cpu);cpu.ptr+=srvStep;
    }
    auto transition=Barrier(output,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);list->ResourceBarrier(1,&transition);
    const auto rtv=AaRtv(output,slot*16+pass);list->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
    const float zero[4]{};list->ClearRenderTargetView(rtv,zero,0,nullptr);
    ID3D12DescriptorHeap* heap=aaSrvs.Get();list->SetDescriptorHeaps(1,&heap);list->SetGraphicsRootSignature(aaRoot.Get());list->SetPipelineState(pipeline);
    auto gpu=aaSrvs->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=(slot*64+pass*6)*srvStep;
    list->SetGraphicsRootDescriptorTable(0,gpu);list->SetGraphicsRoot32BitConstants(1,24,constants,0);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);list->DrawInstanced(3,1,0,0);
    std::swap(transition.Transition.StateBefore,transition.Transition.StateAfter);list->ResourceBarrier(1,&transition);
}
void AaCopyResource(ID3D12GraphicsCommandList* list,ID3D12Resource* destination,ID3D12Resource* source,
    D3D12_RESOURCE_STATES dstState,D3D12_RESOURCE_STATES srcState) {
    D3D12_RESOURCE_BARRIER barriers[]={Barrier(source,srcState,D3D12_RESOURCE_STATE_COPY_SOURCE),Barrier(destination,dstState,D3D12_RESOURCE_STATE_COPY_DEST)};
    list->ResourceBarrier(2,barriers);list->CopyResource(destination,source);
    for(auto& b:barriers)std::swap(b.Transition.StateBefore,b.Transition.StateAfter);list->ResourceBarrier(2,barriers);
}
MmsDx12GeometrySurfaceV1 BeginPathOutline(Frame& frame, unsigned slot, UINT w, UINT h, DXGI_SAMPLE_DESC samples) {
    auto& texture = frame.pathOutline;
    const auto cached = texture ? texture->GetDesc() : D3D12_RESOURCE_DESC{};
    constexpr auto format = DXGI_FORMAT_B8G8R8A8_UNORM;
    auto view = rtvs->GetCPUDescriptorHandleForHeapStart();
    view.ptr += (15 + slot) * rtvStep;
    if (cached.Width != w || cached.Height != h || cached.SampleDesc.Count != samples.Count ||
        cached.SampleDesc.Quality != samples.Quality) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = w;
        desc.Height = h;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc = samples;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_CLEAR_VALUE clear{format};
        Check12(Device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, IID_PPV_ARGS(texture.ReleaseAndGetAddressOf())),
            "native path tracing outline");
        Device()->CreateRenderTargetView(texture.Get(), nullptr, view);
        frame.pathOutlineResolve.Reset();
    }
    const float transparent[4]{};
    frame.list->ClearRenderTargetView(view, transparent, 0, nullptr);
    return {texture.Get(), rtvs.Get(), view, format, w, h, samples};
}
ID3D12Resource* PresentSceneColor(ID3D12GraphicsCommandList* list, unsigned slot,
                                const MmsDx12GeometrySurfaceV1& color, D3D12_CPU_DESCRIPTOR_HANDLE viewportRtv,
                                bool premultiplied = false) {
    constexpr auto shaderRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    auto* viewport = frames[slot].color.Get();
    auto* texture = color.resource;
    auto desc = texture->GetDesc();
    const auto subresource = ScriptColorSubresource(Device(), color);
    const bool face = subresource != D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (desc.SampleDesc.Count > 1) {
        // A plug-in may decline postprocessing after rendering into an MSAA target.
        // Restore its input state and present the resolved image through the usual path.
        const bool typeless = desc.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
            desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || desc.Format == DXGI_FORMAT_B8G8R8X8_TYPELESS;
        const auto format = typeless
            ? (useSrgbResolve ? mms::dx12::SrgbViewFormat(color.format) : color.format)
            : desc.Format;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
        if (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
            !(support.Support1 & D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE)) return nullptr;
        auto& resolved = premultiplied ? frames[slot].pathOutlineResolve : frames[slot].fallbackSceneResolve;
        const auto cached = resolved ? resolved->GetDesc() : D3D12_RESOURCE_DESC{};
        if (cached.Width != desc.Width || cached.Height != desc.Height || cached.Format != desc.Format) {
            auto single = desc;
            single.Alignment = 0;
            single.SampleDesc = {1, 0};
            single.Flags = D3D12_RESOURCE_FLAG_NONE;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            Check12(Device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &single, shaderRead, nullptr,
                IID_PPV_ARGS(resolved.ReleaseAndGetAddressOf())), "native scene fallback resolve");
        }
        D3D12_RESOURCE_BARRIER transitions[] = {
            Barrier(texture, shaderRead, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
            Barrier(resolved.Get(), shaderRead, D3D12_RESOURCE_STATE_RESOLVE_DEST)};
        list->ResourceBarrier(2, transitions);
        list->ResolveSubresource(resolved.Get(), 0, texture, 0, format);
        for (auto& barrier : transitions) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(2, transitions);
        texture = resolved.Get();
        desc = texture->GetDesc();
    }
    if (!premultiplied && !face && desc.MipLevels == 1 && color.format == viewport->GetDesc().Format &&
        color.width == width && color.height == height) {
        AaCopyResource(list, viewport, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, shaderRead);
        return texture;
    }

    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{color.format};
    if (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
        !(support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)) return nullptr;
    EnsureAaBindings();
    auto& pipeline = premultiplied ? aaOutlineOver : face ? aaCopyArray : aaCopy;
    QuadPipeline(pipeline, aaRoot.Get(), face ? aaArrayCopyShader : aaQuad, face ? "copyFace" : "copy", premultiplied);

    // A declined viewport pass may need both the fallback scene and the outline.
    const auto descriptor = slot * 64 + (premultiplied ? 6 : 5) * 6;
    auto cpu = aaSrvs->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += descriptor * srvStep;
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = color.format;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (face) {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Texture2DArray = {0, 1, subresource / desc.MipLevels, 1, 0, 0.f};
    } else {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
    }
    Device()->CreateShaderResourceView(texture, &view, cpu);
    auto gpu = aaSrvs->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += descriptor * srvStep;

    SetScriptViewport(list, width, height);
    list->OMSetRenderTargets(1, &viewportRtv, FALSE, nullptr);
    ID3D12DescriptorHeap* heap = aaSrvs.Get();
    list->SetDescriptorHeaps(1, &heap);
    list->SetGraphicsRootSignature(aaRoot.Get());
    list->SetPipelineState(pipeline.Get());
    list->SetGraphicsRootDescriptorTable(0, gpu);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    return texture;
}

bool AaFinish(ID3D12GraphicsCommandList* list, unsigned slot, bool sceneTargets, ID3D12Resource*& beautyOutline) {
    if (!aaEnabled) return false;
    const bool allowTemporal = !sceneTargets;
    auto& f=aaFrames[slot];auto& old=aaFrames[aaSamples?aaLastSlot:slot];auto* source=f.source.Get();
    AaCopyResource(list,source,frames[slot].color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    float values[24]{};values[0]=1.f/width;values[1]=1.f/height;
    values[4]=.5f/width;values[5]=.5f/height;values[6]=1-values[4];values[7]=1-values[5];
    const auto inputs=[&](ID3D12Resource* a,ID3D12Resource* b=nullptr,ID3D12Resource* c=nullptr,ID3D12Resource* d=nullptr,ID3D12Resource* e=nullptr,ID3D12Resource* g=nullptr){
        return std::array<ID3D12Resource*,6>{a,b?b:source,c?c:source,d?d:source,e?e:source,g?g:source};};
    if (aaOutlines && !sceneTargets) {
        // Use the DX9 outline-only FXAA mode before applying the requested AA.
        values[16]=values[18]=1;
        AaDraw(list,slot,4,f.softenedScene.Get(),aaFxaa.Get(),inputs(source,f.outlineMask.Get()),values);
        values[16]=values[18]=0;
        source=f.softenedScene.Get();
    }
    if(aaAlgorithm==antialias::Algorithm::Fxaa || aaAlgorithm==antialias::Algorithm::Taa) {
        AaDraw(list,slot,0,f.spatial.Get(),aaFxaa.Get(),inputs(source),values);
        if(allowTemporal && aaAlgorithm==antialias::Algorithm::Taa) {
            values[2]=aaSamples?std::min(.95f,float(aaSamples)/(aaSamples+1)):0;
            values[8]=f.jitter[0];values[9]=f.jitter[1];values[10]=values[11]=.002f;
            values[12]=old.jitter[0];values[13]=old.jitter[1];
            AaDraw(list,slot,1,f.resolved.Get(),aaTemporal.Get(),inputs(f.spatial.Get(),aaSamples?old.resolved.Get():source,f.motion.Get(),aaSamples?old.motion.Get():f.motion.Get()),values);
        } else AaCopyResource(list,f.resolved.Get(),f.spatial.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    } else {
        const bool temporal=allowTemporal && AaTemporalMode(aaAlgorithm);
        const bool enhanced=aaAlgorithm==antialias::Algorithm::Smaa || aaAlgorithm==antialias::Algorithm::SmaaT2xEnhanced;
        auto& pipeline=aaSmaa[unsigned(enhanced)+2*unsigned(temporal)];
        values[2]=float(width);values[3]=float(height);
        if(temporal)values[8]=values[9]=values[10]=aaSamples%2?2.f:1.f;
        values[12]=aaSamples?1.f:0.f;values[13]=values[14]=.002f;
        values[20]=f.jitter[0];values[21]=f.jitter[1];values[22]=old.jitter[0];values[23]=old.jitter[1];
        AaDraw(list,slot,0,f.edges.Get(),pipeline[0].Get(),inputs(source),values);
        AaDraw(list,slot,1,f.weights.Get(),pipeline[1].Get(),inputs(f.edges.Get(),aaArea.Get(),aaSearch.Get()),values);
        AaDraw(list,slot,2,f.spatial.Get(),pipeline[2].Get(),inputs(source,f.weights.Get(),f.motion.Get()),values);
        if(temporal)AaDraw(list,slot,3,f.resolved.Get(),pipeline[3].Get(),inputs(f.spatial.Get(),old.spatial.Get(),f.motion.Get(),old.motion.Get(),source,f.weights.Get()),values);
        else AaCopyResource(list,f.resolved.Get(),f.spatial.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    AaCopyResource(list,frames[slot].color.Get(),f.resolved.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (beautyOutline && !sceneTargets) {
        // Keep every named layer outside scene AA. The scene copy is free now,
        // so filter only the premultiplied outline using transparent-export FXAA.
        values[3] = 1.f;
        values[8] = values[9] = 0.f;
        AaDraw(list, slot, 7, f.source.Get(), aaFxaa.Get(), inputs(beautyOutline, f.outlineMask.Get(),
            beautyOutline, beautyOutline, beautyOutline, beautyOutline), values);
        beautyOutline = f.source.Get();
    }
    // Only advance temporal history when temporal accumulation actually ran.
    return allowTemporal || !AaTemporalMode(aaAlgorithm);
}

static DXGI_FORMAT NamedLayerSrvFormat(DXGI_FORMAT fmt) noexcept {
    switch (fmt) {
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_R32_TYPELESS:
        return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS:
        return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R32G8X24_TYPELESS:
        return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    default:
        return fmt;
    }
}

void EnsureNamedLayerCompositor() {
    if (namedLayerRoot && namedLayerPso && namedLayerSrvs) return;
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, 5};
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &range};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    if (!namedLayerRoot) QuadRoot(params, namedLayerRoot);

    static constexpr char kNamedLayerCompositeHlsl[] = R"(
cbuffer LayerParams : register(b0) {
    float opacity;
    uint blendMode;
    uint flags;
    uint hasDepthPair;
    uint hasOutline;
};
Texture2D baseTex : register(t0);
Texture2D layerTex : register(t1);
Texture2D<float> baseDepth : register(t2);
Texture2D<float> layerDepth : register(t3);
Texture2D outlineTex : register(t4);
SamplerState linearClamp : register(s0);
SamplerState pointClamp : register(s1);
float4 compositePS(float2 uv : TEXCOORD0) : SV_Target0 {
    float4 dst = baseTex.SampleLevel(linearClamp, uv, 0);
    float4 src = layerTex.SampleLevel(linearClamp, uv, 0);
    if ((flags & 4u) != 0u) {
        src.rgb = pow(saturate(src.rgb), 1.0 / 2.2);
    }
    // The base already has its outline. Blend two outlined colors so partial
    // opacity preserves coverage and earlier layers keep their original order.
    if (hasOutline != 0u) {
        float4 ink = outlineTex.SampleLevel(linearClamp, uv, 0);
        src.rgb = ink.rgb + (1.0 - ink.a) * src.rgb;
    }
    float a = saturate(opacity * (((flags & 1u) != 0u) ? saturate(src.a) : 1.0));
    float3 outRgb = dst.rgb;
    if (blendMode == 1u) {
        outRgb = lerp(dst.rgb, src.rgb, a);
    } else if (blendMode == 2u) {
        outRgb = dst.rgb + src.rgb * a;
    } else if (blendMode == 3u) {
        outRgb = lerp(dst.rgb, dst.rgb * src.rgb, a);
    } else if (blendMode == 4u) {
        outRgb = lerp(dst.rgb, 1.0 - (1.0 - dst.rgb) * (1.0 - src.rgb), a);
    } else if (blendMode == 5u) {
        if (hasDepthPair != 0u) {
            float dstD = baseDepth.SampleLevel(pointClamp, uv, 0);
            float srcD = layerDepth.SampleLevel(pointClamp, uv, 0);
            if (srcD <= dstD + 1e-5) outRgb = lerp(dst.rgb, src.rgb, a);
        } else {
            outRgb = lerp(dst.rgb, src.rgb, a);
        }
    }
    return float4(saturate(outRgb), dst.a);
}
)";
    QuadPipeline(namedLayerPso, namedLayerRoot.Get(), kNamedLayerCompositeHlsl, "compositePS");

    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.NumDescriptors = 3u * MMS_DX12_FRAME_LAYER_MAX * 5u;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    Check12(Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&namedLayerSrvs)), "native named layer SRVs");
}

void CompositeNamedLayers(ID3D12GraphicsCommandList* list, Frame& frame, unsigned slot,
                          D3D12_CPU_DESCRIPTOR_HANDLE viewportRtv,
                          const MmsDx12GeometrySurfaceV1& depthSource, ID3D12Resource* beautyOutline) {
    MmsDx12FrameLayerListV1 layerList{};
    if (plugins::QueryDx12FrameLayers(layerList) != MMS_OK || layerList.count == 0) return;
    bool hasAuto = false;
    for (uint32_t i = 0; i < layerList.count; ++i) {
        const auto& l = layerList.layers[i];
        if ((l.flags & MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE) && l.color &&
            l.blendMode != MMS_DX12_LAYER_BLEND_NONE && l.opacity > 0.0f) {
            hasAuto = true;
            break;
        }
    }
    if (!hasAuto) return;

    EnsureNamedLayerCompositor();
    const auto colorDesc = frame.color->GetDesc();
    if (!frame.layerBaseCopy ||
        frame.layerBaseCopy->GetDesc().Width != colorDesc.Width ||
        frame.layerBaseCopy->GetDesc().Height != colorDesc.Height ||
        frame.layerBaseCopy->GetDesc().Format != colorDesc.Format) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        auto copyDesc = colorDesc;
        copyDesc.Alignment = 0;
        copyDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
        Check12(Device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &copyDesc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
            IID_PPV_ARGS(frame.layerBaseCopy.ReleaseAndGetAddressOf())), "native named layer base copy");
    }

    ID3D12Resource* resolvedSceneDepth = nullptr;
    for (uint32_t i = 0; i < layerList.count; ++i) {
        const auto& l = layerList.layers[i];
        if (!(l.flags & MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE) || !l.color ||
            l.blendMode == MMS_DX12_LAYER_BLEND_NONE || l.opacity <= 0.0f) continue;

        const bool wantDepth = l.blendMode == MMS_DX12_LAYER_BLEND_DEPTH_COMPOSITE && l.depth != nullptr;
        if (wantDepth && !resolvedSceneDepth) {
            resolvedSceneDepth = ResolvePluginDepth(list, frame, slot, depthSource);
        }
        const bool hasDepthPair = wantDepth && resolvedSceneDepth != nullptr;

        AaCopyResource(list, frame.layerBaseCopy.Get(), frame.color.Get(),
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);

        const auto baseIndex = (slot * MMS_DX12_FRAME_LAYER_MAX + i) * 5u;
        auto cpu = namedLayerSrvs->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += baseIndex * srvStep;

        D3D12_SHADER_RESOURCE_VIEW_DESC baseSrv{};
        baseSrv.Format = NamedLayerSrvFormat(colorDesc.Format);
        baseSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        baseSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        baseSrv.Texture2D.MipLevels = 1;
        Device()->CreateShaderResourceView(frame.layerBaseCopy.Get(), &baseSrv, cpu);

        D3D12_SHADER_RESOURCE_VIEW_DESC layerSrv{};
        layerSrv.Format = NamedLayerSrvFormat(l.colorFormat != DXGI_FORMAT_UNKNOWN ? l.colorFormat : l.color->GetDesc().Format);
        layerSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        layerSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        layerSrv.Texture2D.MipLevels = 1;
        auto cpu1 = cpu; cpu1.ptr += srvStep;
        Device()->CreateShaderResourceView(l.color, &layerSrv, cpu1);

        auto cpu2 = cpu; cpu2.ptr += 2u * srvStep;
        auto cpu3 = cpu; cpu3.ptr += 3u * srvStep;
        if (hasDepthPair) {
            D3D12_SHADER_RESOURCE_VIEW_DESC dSrv{};
            dSrv.Format = NamedLayerSrvFormat(resolvedSceneDepth->GetDesc().Format);
            dSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            dSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            dSrv.Texture2D.MipLevels = 1;
            Device()->CreateShaderResourceView(resolvedSceneDepth, &dSrv, cpu2);

            dSrv.Format = NamedLayerSrvFormat(l.depthFormat != DXGI_FORMAT_UNKNOWN ? l.depthFormat : l.depth->GetDesc().Format);
            Device()->CreateShaderResourceView(l.depth, &dSrv, cpu3);
        } else {
            Device()->CreateShaderResourceView(frame.layerBaseCopy.Get(), &baseSrv, cpu2);
            Device()->CreateShaderResourceView(l.color, &layerSrv, cpu3);
        }

        const bool includeOutline = beautyOutline && !std::strcmp(l.name, "dxr.beauty");
        auto cpu4 = cpu; cpu4.ptr += 4u * srvStep;
        Device()->CreateShaderResourceView(includeOutline ? beautyOutline : nullptr, &baseSrv, cpu4);
        const bool transitionColor = (l.colorState & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) == 0;
        const bool transitionDepth = hasDepthPair && (l.depthState & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) == 0;
        std::array<D3D12_RESOURCE_BARRIER, 3> preBarriers{};
        UINT preCount = 0;
        if (transitionColor) preBarriers[preCount++] = Barrier(l.color, l.colorState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (hasDepthPair) preBarriers[preCount++] = Barrier(resolvedSceneDepth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (transitionDepth) preBarriers[preCount++] = Barrier(l.depth, l.depthState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (preCount) list->ResourceBarrier(preCount, preBarriers.data());

        ID3D12DescriptorHeap* heap = namedLayerSrvs.Get();
        list->SetDescriptorHeaps(1, &heap);
        list->SetGraphicsRootSignature(namedLayerRoot.Get());
        list->SetPipelineState(namedLayerPso.Get());
        struct { float opacity; uint32_t blendMode; uint32_t flags; uint32_t hasDepthPair; uint32_t hasOutline; } constants{
            l.opacity, l.blendMode, l.flags, hasDepthPair ? 1u : 0u, includeOutline ? 1u : 0u
        };
        list->SetGraphicsRoot32BitConstants(0, 5, &constants, 0);
        auto gpu = namedLayerSrvs->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += baseIndex * srvStep;
        list->SetGraphicsRootDescriptorTable(1, gpu);
        SetScriptViewport(list, width, height);
        list->OMSetRenderTargets(1, &viewportRtv, FALSE, nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);

        if (preCount) {
            for (UINT b = 0; b < preCount; ++b)
                std::swap(preBarriers[b].Transition.StateBefore, preBarriers[b].Transition.StateAfter);
            list->ResourceBarrier(preCount, preBarriers.data());
        }
    }
}
