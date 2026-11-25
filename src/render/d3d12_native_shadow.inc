    // All shadow work consumes the same skinned GPU buffer as the visible pass.
    // Each swap-chain slot owns its shadow targets and descriptors until fenced.
    struct ShadowFrame {
        ComPtr<ID3D12Resource> depth, color;
        unsigned size = 0;
    };
    // RTV slot 10 belongs to the HUD; each swap-chain slot's ZPlot colour
    // target takes the next one so the two passes cannot overwrite each
    // other's descriptor.
    static constexpr unsigned kShadowRtvStart = 11;
    std::array<ShadowFrame,3> shadowFrames;
    int lastShadowMode=-1;
    ComPtr<ID3D12RootSignature> shadowRoot,shadowBoundsRoot;
    ComPtr<ID3D12PipelineState> shadowBoundsPso;
    std::array<ComPtr<ID3D12PipelineState>,2> shadowPso;
    std::array<ScenePipeline, 2> zplotPipelines{};
    ComPtr<ID3DBlob> zplotVertexShader, zplotPixelShader;
    std::array<float,16> shadowProjection{},shadowToNative{};
    struct ShadowConstants {float projection[16];unsigned count;float padding[3];};
    static constexpr auto shadowRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    ComPtr<ID3D12Resource> shadowFitBounds;

#include "d3d12_native_shadow_coverage.inc"

    void AllocateShadowTargets(unsigned slot, unsigned requested, bool zplot) {
        auto& shadow = shadowFrames[slot];
        if (shadow.size == requested && (!zplot || shadow.color)) return;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        for (unsigned size = requested;; size /= 2) {
            if (shadow.size == size && (!zplot || shadow.color)) return;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = desc.Height = size;
            desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = DXGI_FORMAT_D32_FLOAT;
            clear.DepthStencil.Depth = 1.f;
            ComPtr<ID3D12Resource> depth, color;
            HRESULT hr = S_OK;
            if (size == shadow.size) depth = shadow.depth;
            else hr = Device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                shadowRead, &clear, IID_PPV_ARGS(&depth));
            if (SUCCEEDED(hr) && zplot) {
                desc.Format = DXGI_FORMAT_R32_FLOAT;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                clear = {DXGI_FORMAT_R32_FLOAT, {1,1,1,1}};
                hr = Device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                    shadowRead, &clear, IID_PPV_ARGS(&color));
            }
            if (hr == E_OUTOFMEMORY && size > 512) continue;
            Check12(hr, "allocate native shadow targets");
            shadow.depth = std::move(depth);
            shadow.color = std::move(color);
            shadow.size = size;
            D3D12_DEPTH_STENCIL_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_D32_FLOAT;
            view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            auto dsv = dsvs->GetCPUDescriptorHandleForHeapStart();
            dsv.ptr += (slot + 3) * Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
            Device()->CreateDepthStencilView(shadow.depth.Get(), &view, dsv);
            if (zplot) {
                auto rtv = rtvs->GetCPUDescriptorHandleForHeapStart();
                rtv.ptr += (kShadowRtvStart + slot) * rtvStep;
                Device()->CreateRenderTargetView(shadow.color.Get(), nullptr, rtv);
            }
            return;
        }
    }

    void InitializeShadow() {
        if(shadowBoundsPso)return;
        // Material ABI t6 describes a second fit after the b0 projection.
        // Coverage is already fitted, so this immutable box gives identity.
        constexpr uint32_t neutral[]{0x80000000u,0x80000000u,0xbf000000u,0x80000000u,0x80000000u,0xbf000000u};
        Upload(shadowFitBounds, neutral, sizeof(neutral));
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
    void InitializeZPlot() {
        if (zplotPipelines[0].pso) return;
        zplotVertexShader = Compile(kNativeShader, "zplotVS", "vs_5_1");
        zplotPixelShader = Compile(kNativeShader, "zplotPS", "ps_5_1");
        for (unsigned i = 0; i < zplotPipelines.size(); ++i) {
            auto& pipeline = zplotPipelines[i];
            auto& desc = pipeline.desc;
            desc = drawPipelines[i];
            desc.VS = {zplotVertexShader->GetBufferPointer(), zplotVertexShader->GetBufferSize()};
            desc.PS = {zplotPixelShader->GetBufferPointer(), zplotPixelShader->GetBufferSize()};
            desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
            desc.BlendState.RenderTarget[0].BlendEnable = FALSE;
            Check12(Device()->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline.pso)), "native ZPlot PSO");
        }
    }

    void RecordZPlot(MMDApp& app, Frame& frame, unsigned slot, ID3D12Resource* vertices,
                     const MmsDx12GeometrySurfaceV1& color, const MmsDx12GeometrySurfaceV1& depth,
                     const float world[16], const D3DMATRIX& view, const D3DMATRIX& projection,
                     const D3DMATRIX& wvp, const D3DMATRIX& wv) {
        InitializeZPlot();
        auto* commands = frame.list.Get();
        commands->OMSetRenderTargets(1, &color.view, FALSE, &depth.view);
        SetScriptViewport(commands, color.width, color.height);
        SetGeometryHeaps(frame, commands);
        commands->SetGraphicsRootSignature(drawRoot.Get());
        commands->SetGraphicsRootShaderResourceView(0, vertices->GetGPUVirtualAddress());
        commands->SetGraphicsRootShaderResourceView(3, vertices->GetGPUVirtualAddress());
        commands->SetGraphicsRootShaderResourceView(15, frame.geometrySource);
        BindShadow(commands, slot, true);
        const D3D12_INDEX_BUFFER_VIEW index{frame.indices->GetGPUVirtualAddress(),
            UINT(indices.size() * sizeof(uint32_t)), DXGI_FORMAT_R32_UINT};
        commands->IASetIndexBuffer(&index);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        MmsDx12ViewportFrameV1_8 scene{};
        OffscreenReplay context{*this, app, frame, nullptr, slot};
        auto& base = scene.replay.preview.accumulation.lighting.geometry.base;
        base.h = {sizeof(scene), 1, MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR};
        base.color = color.resource;
        base.depth = depth.resource;
        base.colorRtv = color.view;
        base.width = color.width;
        base.height = color.height;
        std::copy_n(app.LightDirection(), 3, base.lightDirection);
        std::memcpy(base.worldViewProjection, &wvp, sizeof(base.worldViewProjection));
        std::memcpy(scene.world, world, sizeof(scene.world));
        std::memcpy(scene.view, &view, sizeof(scene.view));
        std::memcpy(scene.projection, &projection, sizeof(scene.projection));
        scene.objects = viewportObjects.data();
        scene.objectCount = static_cast<uint32_t>(viewportObjects.size());
        scene.readObject = ReadViewportObject;
        scene.replay.offscreen = &context;

        GeometryBatch batch{Device()};
        batch.uploadOwner = this;
        batch.uploadFrame = &frame;
        batch.script.colors[0] = color;
        batch.script.depth = depth;
        batch.script.scene = &scene;
        batch.script.submit = GeometryBatch::SubmitScript;
        std::fill_n(batch.script.clearColor, 4, 1.f);
        batch.script.clearDepth = 1.f;
        UploadGeometryConstants(frame.offscreenConstants,
            GeometryConstants(app, wvp, wv, world, &view._11, &projection._11, width, height, true));
        frame.offscreenConstantsReady = true;

        std::vector<size_t> casters;
        for (size_t i = 0; i < draws.size(); ++i)
            if (!draws[i].carrierOnly && draws[i].zplotCaster && draws[i].count) casters.push_back(i);
        std::stable_sort(casters.begin(), casters.end(), [&](size_t a, size_t b) {
            return std::make_pair(!draws[a].accessory, draws[a].modelSlot) <
                std::make_pair(!draws[b].accessory, draws[b].modelSlot);
        });
        for (const auto i : casters) {
            const auto& draw = draws[i];
            const auto& pipeline = zplotPipelines[draw.shadowTwoSided];
            auto replacement = SelectMaterial(app, batch, draw, pipeline.desc, MMS_DX12_GEOMETRY_ZPLOT,
                MMS_DX12_MATERIAL_SCENE_TARGETS);
            const auto constants = frame.offscreenConstants->GetGPUVirtualAddress() + 2 * i * constantStride;
            BindDrawTextures(commands, draw, slot, false);
            DrawMaterialGeometry(frame, slot, commands, draw, batch, constants, std::move(replacement), pipeline.pso.Get());
        }
    }

    void PrepareShadow(MMDApp& app, Frame& f, unsigned slot, const gpu::Ticket& ticket, bool enabled,
                       const float world[16], const D3DMATRIX& view, const D3DMATRIX& projection,
                       const D3DMATRIX& wvp, const D3DMATRIX& wv) {
        InitializeShadow();
        auto& shadow = shadowFrames[slot];
        const bool zplot = enabled && plugins::HasDx12MaterialSelectors(MMS_DX12_MATERIAL_ZPLOT_MINOR);
        const unsigned size = shadow.size;
        auto dsv = dsvs->GetCPUDescriptorHandleForHeapStart();
        dsv.ptr += (slot + 3) * Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        auto rtv = rtvs->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += (kShadowRtvStart + slot) * rtvStep;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = 1;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        auto handle = srvs->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += (90000 + slot) * srvStep;
        Device()->CreateShaderResourceView(zplot ? shadow.color.Get() : shadow.depth.Get(), &srv, handle);
        const auto native=NativeShadowComparisonProjection(app.LightDirection(),app.SelfShadowMode());
        d3dx::D3DXMATRIXF inverse{};auto& api=d3dx::Get();
        api.inverse(&inverse,nullptr,reinterpret_cast<const d3dx::D3DXMATRIXF*>(shadowProjection.data()));
        api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(shadowToNative.data()),&inverse,
            reinterpret_cast<const d3dx::D3DXMATRIXF*>(native.data()));
        auto b=Barrier(shadow.depth.Get(), shadowRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        f.list->ResourceBarrier(1,&b);f.list->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);
        if(enabled) {
            ShadowConstants c{};memcpy(c.projection,shadowProjection.data(),64);
            if (zplot) {
                auto colorBarrier = Barrier(shadow.color.Get(), shadowRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
                f.list->ResourceBarrier(1, &colorBarrier);
                constexpr float clear[]{1, 1, 1, 1};
                f.list->ClearRenderTargetView(rtv, clear, 0, nullptr);
                RecordZPlot(app, f, slot, skin.OutputResource(ticket),
                    {shadow.color.Get(), rtvs.Get(), rtv, DXGI_FORMAT_R32_FLOAT, size, size, {1, 0}},
                    {shadow.depth.Get(), dsvs.Get(), dsv, DXGI_FORMAT_D32_FLOAT, size, size, {1, 0}},
                    world, view, projection, wvp, wv);
                std::swap(colorBarrier.Transition.StateBefore, colorBarrier.Transition.StateAfter);
                f.list->ResourceBarrier(1, &colorBarrier);
                std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
                f.list->ResourceBarrier(1, &b);
                return;
            }
            f.list->OMSetRenderTargets(0,nullptr,FALSE,&dsv);
            D3D12_VIEWPORT vp{0,0,float(size),float(size),0,1};D3D12_RECT rect{0,0,LONG(size),LONG(size)};
            f.list->RSSetViewports(1,&vp);f.list->RSSetScissorRects(1,&rect);
            f.list->SetGraphicsRootSignature(shadowRoot.Get());
            f.list->SetGraphicsRootShaderResourceView(0,skin.OutputResource(ticket)->GetGPUVirtualAddress());
            f.list->SetGraphicsRootShaderResourceView(1,shadowFitBounds->GetGPUVirtualAddress());
            f.list->SetGraphicsRoot32BitConstants(2,20,&c,0);
            D3D12_INDEX_BUFFER_VIEW ib{f.indices->GetGPUVirtualAddress(),UINT(indices.size()*4),DXGI_FORMAT_R32_UINT};
            f.list->IASetIndexBuffer(&ib);f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            for(const auto& draw:draws)if(!draw.carrierOnly && draw.castsShadow && draw.count && draw.materialAmbient[3]>0) {
                f.list->SetPipelineState(shadowPso[draw.shadowTwoSided?1:0].Get());
                f.list->DrawIndexedInstanced(draw.count,1,draw.first,0,0);
            }
        }
        std::swap(b.Transition.StateBefore,b.Transition.StateAfter);f.list->ResourceBarrier(1,&b);
    }
    void BindShadow(ID3D12GraphicsCommandList* commands, unsigned slot, bool writing = false) {
        auto srv=srvs->GetGPUDescriptorHandleForHeapStart();
        srv.ptr += uint64_t(writing ? NullShadowSrv : 90000 + slot) * srvStep;
        commands->SetGraphicsRootDescriptorTable(4,srv);
        commands->SetGraphicsRootShaderResourceView(5,shadowFitBounds->GetGPUVirtualAddress());
    }
