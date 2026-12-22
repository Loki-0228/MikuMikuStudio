    ComPtr<ID3D12RootSignature> projectedDepthRoot;
    ComPtr<ID3D12DescriptorHeap> projectedDepthSrvs;
    std::map<std::tuple<DXGI_FORMAT, unsigned, unsigned, bool>, ComPtr<ID3D12PipelineState>> projectedDepthCopies;

    MmsDx12GeometrySurfaceV1 StencilDepth(StencilAttachment& surface, const MmsDx12GeometrySurfaceV1& source) {
        constexpr auto format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        // A redirected target can change the sample pattern at the same size and count.
        const auto cached = surface.resource ? surface.resource->GetDesc() : D3D12_RESOURCE_DESC{};
        if (!surface.resource || cached.Width != source.width || cached.Height != source.height ||
            cached.SampleDesc.Count != source.samples.Count || cached.SampleDesc.Quality != source.samples.Quality) {
            D3D12_HEAP_PROPERTIES memory{};
            memory.Type = D3D12_HEAP_TYPE_DEFAULT;
            auto desc = source.resource->GetDesc();
            desc.Format = mms::dx12::GetDepthFormats(format).resource;
            desc.Alignment = 0;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = format;
            clear.DepthStencil.Depth = 1.f;
            Check12(Device()->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(surface.resource.ReleaseAndGetAddressOf())),
                "native depth stencil");
            if (!surface.dsv) {
                const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
                Check12(Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&surface.dsv)), "native stencil DSV");
            }
            D3D12_DEPTH_STENCIL_VIEW_DESC view{};
            view.Format = format;
            view.ViewDimension = source.samples.Count > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
            Device()->CreateDepthStencilView(surface.resource.Get(), &view, surface.dsv->GetCPUDescriptorHandleForHeapStart());
        }
        return {surface.resource.Get(), surface.dsv.Get(), surface.dsv->GetCPUDescriptorHandleForHeapStart(),
            format, source.width, source.height, source.samples};
    }

    void CopyProjectedDepth(ID3D12GraphicsCommandList* commands, unsigned descriptor,
                            const MmsDx12GeometrySurfaceV1& source, const MmsDx12GeometrySurfaceV1& target) {
        if (!projectedDepthRoot) {
            D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
            D3D12_ROOT_PARAMETER param{};
            param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            param.DescriptorTable = {1, &range};
            param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            Root(&param, 1, projectedDepthRoot);
            const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 9,
                D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
            Check12(Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&projectedDepthSrvs)), "native projected depth SRVs");
        }
        const bool multisample = source.samples.Count > 1;
        const bool center = multisample && target.samples.Count > 1 &&
            target.samples.Quality == D3D12_CENTER_MULTISAMPLE_PATTERN;
        auto& pso = projectedDepthCopies[{target.format, target.samples.Count, target.samples.Quality, multisample}];
        if (!pso) {
            constexpr char shader[] = R"(
float4 vs(uint id : SV_VertexID) : SV_Position {
    return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
}
Texture2D<float> depth : register(t0);
Texture2DMS<float> depthMsaa : register(t0);
float copyDepth(float4 p : SV_Position) : SV_Depth { return depth.Load(int3(int2(p.xy), 0)); }
float copyMsaa(float4 p : SV_Position, uint sample : SV_SampleIndex) : SV_Depth {
    return depthMsaa.Load(int2(p.xy), sample);
}
// Center patterns disallow sample-frequency shaders. Each instance writes
// one sample with a pixel-frequency shader, preserving distinct depths.
struct CenterVertex { float4 position : SV_Position; nointerpolation uint index : TEXCOORD0; };
CenterVertex centerVS(uint id : SV_VertexID, uint index : SV_InstanceID) {
    CenterVertex v;
    v.position = vs(id);
    v.index = index;
    return v;
}
float copyCenter(CenterVertex v, out uint coverage : SV_Coverage) : SV_Depth {
    coverage = 1u << v.index;
    return depthMsaa.Load(int2(v.position.xy), v.index);
}
)";
            const auto vs = Compile(shader, center ? "centerVS" : "vs", "vs_5_1");
            const auto ps = Compile(shader, center ? "copyCenter" : multisample ? "copyMsaa" : "copyDepth", "ps_5_1");
            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = projectedDepthRoot.Get();
            desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            desc.RasterizerState.DepthClipEnable = TRUE;
            desc.RasterizerState.MultisampleEnable = target.samples.Count > 1;
            desc.SampleMask = UINT_MAX;
            desc.SampleDesc = target.samples;
            desc.DSVFormat = target.format;
            desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            desc.DepthStencilState.DepthEnable = TRUE;
            desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            desc.DepthStencilState.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
            desc.DepthStencilState.BackFace = desc.DepthStencilState.FrontFace;
            auto& blend = desc.BlendState.RenderTarget[0];
            blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
            blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            blend.LogicOp = D3D12_LOGIC_OP_NOOP;
            Check12(Device()->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso)), "native projected depth copy PSO");
        }

        auto cpu = projectedDepthSrvs->GetCPUDescriptorHandleForHeapStart();
        auto gpu = projectedDepthSrvs->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += descriptor * srvStep;
        gpu.ptr += uint64_t(descriptor) * srvStep;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = mms::dx12::GetDepthFormats(source.format).srv;
        srv.ViewDimension = multisample ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (!multisample) srv.Texture2D.MipLevels = 1;
        Device()->CreateShaderResourceView(source.resource, &srv, cpu);

        auto barrier = Barrier(source.resource, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        commands->ResourceBarrier(1, &barrier);
        ID3D12DescriptorHeap* heap = projectedDepthSrvs.Get();
        commands->SetDescriptorHeaps(1, &heap);
        commands->SetGraphicsRootSignature(projectedDepthRoot.Get());
        commands->SetGraphicsRootDescriptorTable(0, gpu);
        commands->SetPipelineState(pso.Get());
        commands->OMSetRenderTargets(0, nullptr, FALSE, &target.view);
        SetScriptViewport(commands, target.width, target.height);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, center ? target.samples.Count : 1, 0, 0);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        commands->ResourceBarrier(1, &barrier);
    }
