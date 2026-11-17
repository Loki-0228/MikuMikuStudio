    // All shadow work consumes the same skinned GPU buffer as the visible pass.
    // Each swap-chain slot owns its bounds, depth map and descriptors until fenced.
    struct ShadowFrame {
        ComPtr<ID3D12Resource> depth,bounds,reset;
        unsigned size=0;
    };
    std::array<ShadowFrame,3> shadowFrames;
    int lastShadowMode=-1;
    ComPtr<ID3D12RootSignature> shadowRoot,shadowBoundsRoot;
    ComPtr<ID3D12PipelineState> shadowBoundsPso;
    std::array<ComPtr<ID3D12PipelineState>,2> shadowPso;
    std::array<float,16> shadowProjection{},shadowToNative{};
    struct ShadowConstants {float projection[16];unsigned count;float padding[3];};

    void InitializeShadow() {
        if(shadowBoundsPso)return;
        D3D12_ROOT_PARAMETER rp[3]{};
        rp[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        rp[2].Constants={1,0,20};
        Root(rp,3,shadowBoundsRoot);
        auto cs=Compile(kNativeShader,"shadowBoundsCS","cs_5_1");
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature=shadowBoundsRoot.Get();compute.CS={cs->GetBufferPointer(),cs->GetBufferSize()};
        Check12(Device()->CreateComputePipelineState(&compute,IID_PPV_ARGS(&shadowBoundsPso)),"native shadow bounds PSO");
        rp[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;rp[1].Descriptor.ShaderRegister=6;
        Root(rp,3,shadowRoot);
        auto vs=Compile(kNativeShader,"shadowVS","vs_5_1");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=shadowRoot.Get();
        p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};
        p.SampleMask=UINT_MAX;p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.DSVFormat=DXGI_FORMAT_D32_FLOAT;p.SampleDesc.Count=1;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.DepthClipEnable=TRUE;
        p.DepthStencilState.DepthEnable=TRUE;p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
        for(unsigned i=0;i<2;++i) {
            p.RasterizerState.CullMode=i?D3D12_CULL_MODE_NONE:D3D12_CULL_MODE_BACK;
            Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&shadowPso[i])),"native shadow PSO");
        }
    }
    void PrepareShadow(MMDApp* app,Frame& f,unsigned slot,const gpu::Ticket& ticket,bool enabled) {
        InitializeShadow();auto& shadow=shadowFrames[slot];
        const unsigned size=enabled?ShadowQualityMapSize(app->ShadowDistance(),app->ShadowResolutionLimit()):1;
        const auto dsvStep=Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        auto dsv=dsvs->GetCPUDescriptorHandleForHeapStart();dsv.ptr+=(slot+3)*dsvStep;
        bool fresh=shadow.size!=size;
        if(fresh) {
            shadow.depth.Reset();shadow.size=size;
            D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width=d.Height=size;d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R32_TYPELESS;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clear{};clear.Format=DXGI_FORMAT_D32_FLOAT;clear.DepthStencil.Depth=1;
            Check12(Device()->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                &clear,IID_PPV_ARGS(&shadow.depth)),"native shadow depth");
            D3D12_DEPTH_STENCIL_VIEW_DESC view{};view.Format=DXGI_FORMAT_D32_FLOAT;view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
            Device()->CreateDepthStencilView(shadow.depth.Get(),&view,dsv);
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R32_FLOAT;
            srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
            srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            auto handle=srvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=(90000+slot)*srvStep;
            Device()->CreateShaderResourceView(shadow.depth.Get(),&srv,handle);
        }
        Buffer(shadow.bounds,24,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        const unsigned reset[]={~0u,~0u,~0u,0,0,0};Upload(shadow.reset,reset,sizeof reset);
        const float origin[3]{};
        shadowProjection=NativeShadowProjection(origin,app->LightDirection(),.1f,1);
        const auto native=NativeShadowComparisonProjection(app->LightDirection(),app->SelfShadowMode());
        d3dx::D3DXMATRIXF inverse{};auto& api=d3dx::Get();
        api.inverse(&inverse,nullptr,reinterpret_cast<const d3dx::D3DXMATRIXF*>(shadowProjection.data()));
        api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(shadowToNative.data()),&inverse,
            reinterpret_cast<const d3dx::D3DXMATRIXF*>(native.data()));
        auto b=Barrier(shadow.depth.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_DEPTH_WRITE);
        f.list->ResourceBarrier(1,&b);f.list->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);
        if(enabled) {
            auto bounds=Barrier(shadow.bounds.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
            f.list->ResourceBarrier(1,&bounds);f.list->CopyBufferRegion(shadow.bounds.Get(),0,shadow.reset.Get(),0,24);
            bounds=Barrier(shadow.bounds.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            f.list->ResourceBarrier(1,&bounds);
            ShadowConstants c{};memcpy(c.projection,shadowProjection.data(),64);c.count=ticket.count;
            f.list->SetPipelineState(shadowBoundsPso.Get());f.list->SetComputeRootSignature(shadowBoundsRoot.Get());
            f.list->SetComputeRootShaderResourceView(0,skin.OutputResource(ticket)->GetGPUVirtualAddress());
            f.list->SetComputeRootUnorderedAccessView(1,shadow.bounds->GetGPUVirtualAddress());
            f.list->SetComputeRoot32BitConstants(2,20,&c,0);f.list->Dispatch((ticket.count+127)/128,1,1);
            bounds=Barrier(shadow.bounds.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            f.list->ResourceBarrier(1,&bounds);
            f.list->OMSetRenderTargets(0,nullptr,FALSE,&dsv);
            D3D12_VIEWPORT vp{0,0,float(size),float(size),0,1};D3D12_RECT rect{0,0,LONG(size),LONG(size)};
            f.list->RSSetViewports(1,&vp);f.list->RSSetScissorRects(1,&rect);
            f.list->SetGraphicsRootSignature(shadowRoot.Get());
            f.list->SetGraphicsRootShaderResourceView(0,skin.OutputResource(ticket)->GetGPUVirtualAddress());
            f.list->SetGraphicsRootShaderResourceView(1,shadow.bounds->GetGPUVirtualAddress());
            f.list->SetGraphicsRoot32BitConstants(2,20,&c,0);
            D3D12_INDEX_BUFFER_VIEW ib{f.indices->GetGPUVirtualAddress(),UINT(indices.size()*4),DXGI_FORMAT_R32_UINT};
            f.list->IASetIndexBuffer(&ib);f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            for(const auto& draw:draws)if(draw.castsShadow && draw.count && draw.materialAmbient[3]>0) {
                f.list->SetPipelineState(shadowPso[draw.shadowTwoSided?1:0].Get());
                f.list->DrawIndexedInstanced(draw.count,1,draw.first,0,0);
            }
        }
        std::swap(b.Transition.StateBefore,b.Transition.StateAfter);f.list->ResourceBarrier(1,&b);
    }
    void BindShadow(Frame& f,unsigned slot) {
        auto srv=srvs->GetGPUDescriptorHandleForHeapStart();srv.ptr+=(90000+slot)*srvStep;
        f.list->SetGraphicsRootDescriptorTable(4,srv);
        f.list->SetGraphicsRootShaderResourceView(5,shadowFrames[slot].bounds->GetGPUVirtualAddress());
    }
