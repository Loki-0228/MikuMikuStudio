    static constexpr char kHudShader[]=R"(
struct Vertex {float4 position;uint color;float2 uv;};
StructuredBuffer<Vertex> vertices:register(t1);
Texture2D atlas:register(t0);
SamplerState linearClamp:register(s0);
cbuffer Screen:register(b0) {float4 rect;float4 options;};
struct Output {float4 position:SV_Position;float4 color:COLOR;float2 uv:TEXCOORD;};
Output vs(uint id:SV_VertexID) {
    Vertex v=vertices[id+uint(options.y)];Output o;
    o.position=float4((v.position.xy+.5-rect.xy)*rect.zw+float2(-1,1),0,1);
    o.color=float4((v.color>>16)&255,(v.color>>8)&255,v.color&255,v.color>>24)/255.;
    o.uv=v.uv;return o;
}
float4 ps(Output i):SV_Target {return i.color*(options.x!=0?atlas.Sample(linearClamp,i.uv):float4(1,1,1,1));}
)";
    struct HudVertex {float x,y,z,rhw;unsigned color;float u,v;};
    static_assert(sizeof(HudVertex)==28);
    struct HudDraw {unsigned first,count,texture;bool lines,sceneClip;};
    struct HudFrame {
        ComPtr<ID3D12Resource> vertices;
        std::array<ComPtr<ID3D12Resource>,2> atlas,atlasUpload;
        std::vector<HudDraw> draws;
    };
    std::array<HudFrame,3> hudFrames;
    ComPtr<ID3D12RootSignature> hudRoot;
    std::array<ComPtr<ID3D12PipelineState>,2> hudPso;
    std::array<std::array<ComPtr<ID3D12PipelineState>,2>,4> hudPsoMsaa;
    // One display-sized HUD target is enough: every frame submits to the same
    // graphics queue, so a later frame cannot overwrite it while an earlier
    // HUD pass is still reading it.
    ComPtr<ID3D12Resource> hudMsaaColor;

    void InitializeHud() {
        if(hudRoot)return;
        D3D12_ROOT_PARAMETER rp[3]{};
        rp[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;rp[0].Descriptor.ShaderRegister=1;
        rp[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;rp[1].Constants.Num32BitValues=8;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0};
        rp[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;rp[2].DescriptorTable={1,&range};
        D3D12_STATIC_SAMPLER_DESC sampler{};sampler.Filter=D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;sampler.MaxLOD=D3D12_FLOAT32_MAX;
        Root(rp,3,hudRoot,&sampler,1);
        auto vs=Compile(kHudShader,"vs","vs_5_1"),ps=Compile(kHudShader,"ps","ps_5_1");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=hudRoot.Get();
        p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        p.SampleMask=UINT_MAX;p.NumRenderTargets=1;p.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;p.SampleDesc.Count=1;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable=TRUE;
        auto& blend=p.BlendState.RenderTarget[0];blend.BlendEnable=TRUE;
        blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOp=D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha=D3D12_BLEND_ONE;blend.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        for(unsigned i=0;i<2;++i){p.PrimitiveTopologyType=i?D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE:D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&hudPso[i])),"native HUD PSO");}
        for(unsigned level=1;level<4;++level) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{DXGI_FORMAT_B8G8R8A8_UNORM,1u<<level,D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE,0};
            if(FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&quality,sizeof quality))||!quality.NumQualityLevels)continue;
            p.SampleDesc.Count=1u<<level;
            for(unsigned i=0;i<2;++i){p.PrimitiveTopologyType=i?D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE:D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&hudPsoMsaa[level][i])),"native HUD multisample PSO");}
        }
    }
    void HudDescriptor(ID3D12Resource* resource,unsigned slot) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.Format=resource->GetDesc().Format;
        d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;d.Texture2D.MipLevels=1;
        d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        auto h=srvs->GetCPUDescriptorHandleForHeapStart();h.ptr+=slot*srvStep;
        Device()->CreateShaderResourceView(resource,&d,h);
    }
    void UploadHudAtlas(IDirect3DTexture9* source,Frame& f,unsigned slot,unsigned index) {
        const unsigned descriptor=HudTextureStart+slot*HudTexturesPerFrame+index+1;
        if(!source){HudDescriptor(TextureResource(nullptr,f),descriptor);return;}
        D3DSURFACE_DESC old{};Check12(source->GetLevelDesc(0,&old),"native HUD atlas description");
        if(old.Format!=D3DFMT_A8R8G8B8 && old.Format!=D3DFMT_X8R8G8B8)
            throw std::runtime_error("native HUD atlas must be BGRA8");
        auto& hud=hudFrames[slot];auto& texture=hud.atlas[index];
        if(!texture || texture->GetDesc().Width!=old.Width || texture->GetDesc().Height!=old.Height) {
            texture.Reset();AaTexture(texture,DXGI_FORMAT_B8G8R8A8_UNORM,old.Width,old.Height);
        }
        const auto desc=texture->GetDesc();D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 total;
        Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&total);
        auto& upload=hud.atlasUpload[index];Buffer(upload,total,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped=nullptr;D3D12_RANGE noRead{0,0};Check12(upload->Map(0,&noRead,&mapped),"native HUD atlas map");
        D3DLOCKED_RECT locked{};const HRESULT read=source->LockRect(0,&locked,nullptr,D3DLOCK_READONLY);
        if(FAILED(read)){upload->Unmap(0,nullptr);Check12(read,"native HUD atlas read");}
        for(unsigned y=0;y<old.Height;++y){auto* row=static_cast<unsigned char*>(mapped)+footprint.Offset+y*footprint.Footprint.RowPitch;
            memcpy(row,static_cast<const unsigned char*>(locked.pBits)+y*locked.Pitch,old.Width*4);
            if(old.Format==D3DFMT_X8R8G8B8)for(unsigned x=0;x<old.Width;++x)row[x*4+3]=255;
        }
        source->UnlockRect(0);upload->Unmap(0,nullptr);
        auto b=Barrier(texture.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);f.list->ResourceBarrier(1,&b);
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=texture.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=footprint;
        f.list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        std::swap(b.Transition.StateBefore,b.Transition.StateAfter);f.list->ResourceBarrier(1,&b);
        HudDescriptor(texture.Get(),descriptor);
    }
    void PrepareHud(MMDApp* app,Frame& f,unsigned slot) {
        InitializeHud();auto& hud=hudFrames[slot];hud.draws.clear();
        HudDescriptor(f.color.Get(),HudTextureStart+slot*HudTexturesPerFrame);
        UploadHudAtlas(app->OverlayTexture(),f,slot,0);
        UploadHudAtlas(app->TextOverlayTexture(),f,slot,1);
        const float l=float(windowScene.left)-.5f,t=float(windowScene.top)-.5f;
        const float r=float(windowScene.right)-.5f,b=float(windowScene.bottom)-.5f;
        std::vector<HudVertex> vertices{{l,t,0,1,~0u,0,0},{r,t,0,1,~0u,1,0},{l,b,0,1,~0u,0,1},
            {l,b,0,1,~0u,0,1},{r,t,0,1,~0u,1,0},{r,b,0,1,~0u,1,1}};
        hud.draws.push_back({0,6,0,false,true});
        const auto append=[&](IDirect3DVertexBuffer9* buffer,unsigned first,unsigned count,unsigned texture,bool lines,bool clip) {
            if(!buffer || !count)return;
            const unsigned stride=lines?20:28;
            D3DVERTEXBUFFER_DESC desc{};Check12(buffer->GetDesc(&desc),"native HUD vertices description");
            if((UINT64(first)+count)*stride>desc.Size)throw std::runtime_error("native HUD vertex range");
            void* data=nullptr;
            // Legacy producers allocate these managed buffers with WRITEONLY;
            // use the same ordinary lock they use, without a READONLY hint.
            Check12(buffer->Lock(first*stride,count*stride,&data,0),"native HUD vertices read");
            const unsigned start=unsigned(vertices.size());
            try {vertices.resize(start+count);}catch(...){buffer->Unlock();throw;}
            for(unsigned i=0;i<count;++i){HudVertex v{};memcpy(&v,static_cast<char*>(data)+i*stride,stride);vertices[start+i]=v;}
            buffer->Unlock();hud.draws.push_back({start,count,texture,lines,clip});
        };
        const unsigned sprites=app->SpriteOverlayPrimitiveCount();
        const unsigned first=std::min(sprites,app->hudSprites.first),end=first+std::min(sprites-first,app->hudSprites.count);
        append(app->SpriteOverlayVertices(),0,first*3,1,false,true);
        append(app->SpriteOverlayVertices(),first*3,(end-first)*3,1,false,false);
        append(app->SpriteOverlayVertices(),end*3,(sprites-end)*3,1,false,true);
        append(app->Renderer()->lineVertexBuffer,0,app->LineOverlayPrimitiveCount()*2,0,true,true);
        append(app->OverlayVertices(),0,app->TextOverlayPrimitiveCount()*3,2,false,false);
        Upload(hud.vertices,vertices.data(),vertices.size()*sizeof(HudVertex));
    }
    void DrawHud(MMDApp* app,ID3D12GraphicsCommandList* commands,Frame& f,unsigned slot) {
        auto& hud=hudFrames[slot];
        // D3D9 draws this batch into the multisampled back buffer it shares
        // with the scene, so the bone markers and guide lines keep coverage
        // antialiasing. The DXGI swap chain buffer is always single-sample, so
        // draw the same HUD pass into a target with the scene's sample count
        // and resolve it into the swap chain: 8x for a MmdOriginal session at
        // 8x, 4x for post-process AA (the scene is single-sample there), and
        // single-sample when AA is off, like the original's unsampled buffer.
        unsigned hudLevel=sampleIndex?sampleIndex:(app->antialiasing.enabled?2u:0u);
        while(hudLevel&&!hudPsoMsaa[hudLevel][0])--hudLevel;
        const bool msaa=hudLevel!=0;
        static const bool hudTrace = [] {
            char value[2]{};
            return GetEnvironmentVariableA("MIKUMIKUSTUDIO_TRACE_HUD_AA", value, sizeof value) > 0 && value[0] != '0';
        }();
        if (hudTrace) {
            static LONG hudTraceCount = 0;
            if ((InterlockedIncrement(&hudTraceCount) % 60) == 1)
                runtime_log::Trace("HUDAA enabled=%d algorithm=%u original=%u sceneSamples=%u hudLevel=%u msaa=%d display=%ux%u draws=%u",
                    int(app->antialiasing.enabled), unsigned(app->antialiasing.algorithm),
                    app->antialiasing.originalSamples, sampleIndex, hudLevel, int(msaa),
                    displayWidth, displayHeight, unsigned(hud.draws.size()));
        }
        if(msaa&&!hudMsaaColor) {
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width=displayWidth;d.Height=displayHeight;d.DepthOrArraySize=1;d.MipLevels=1;
            d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1u<<hudLevel;
            d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{};clear.Format=d.Format;clear.Color[3]=1;
            Check12(Device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&clear,IID_PPV_ARGS(&hudMsaaColor)),"native HUD multisample color");
            auto handle=rtvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=10*rtvStep;
            Device()->CreateRenderTargetView(hudMsaaColor.Get(),nullptr,handle);
        }
        auto colorBarrier=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        commands->ResourceBarrier(1,&colorBarrier);
        D3D12_CPU_DESCRIPTOR_HANDLE target=rtvs->GetCPUDescriptorHandleForHeapStart();
        if(msaa) {
            target.ptr+=10*rtvStep;
        } else {
            D3D12_RESOURCE_BARRIER present=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);
            commands->ResourceBarrier(1,&present);
            target.ptr+=(slot+6)*rtvStep;
        }
        const float black[4]={0,0,0,1};commands->ClearRenderTargetView(target,black,0,nullptr);
        commands->OMSetRenderTargets(1,&target,FALSE,nullptr);
        D3D12_VIEWPORT vp{0,0,float(displayWidth),float(displayHeight),0,1};commands->RSSetViewports(1,&vp);
        ID3D12DescriptorHeap* heaps[]={srvs.Get()};commands->SetDescriptorHeaps(1,heaps);
        commands->SetGraphicsRootSignature(hudRoot.Get());commands->SetGraphicsRootShaderResourceView(0,hud.vertices->GetGPUVirtualAddress());
        float screen[8]={float(windowFrame.left),float(windowFrame.top),2.f/displayWidth,-2.f/displayHeight,1,0,0,0};
        const D3D12_RECT frame{0,0,LONG(displayWidth),LONG(displayHeight)};
        const D3D12_RECT scene{windowScene.left-windowFrame.left,windowScene.top-windowFrame.top,
            windowScene.right-windowFrame.left,windowScene.bottom-windowFrame.top};
        for(const auto& draw:hud.draws) {
            commands->SetPipelineState(msaa?hudPsoMsaa[hudLevel][draw.lines?1:0].Get():hudPso[draw.lines?1:0].Get());
            commands->IASetPrimitiveTopology(draw.lines?D3D_PRIMITIVE_TOPOLOGY_LINELIST:D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commands->RSSetScissorRects(1,draw.sceneClip?&scene:&frame);screen[4]=draw.lines?0.f:1.f;screen[5]=float(draw.first);
            commands->SetGraphicsRoot32BitConstants(1,8,screen,0);
            auto srv=srvs->GetGPUDescriptorHandleForHeapStart();srv.ptr+=(HudTextureStart+slot*HudTexturesPerFrame+draw.texture)*srvStep;
            commands->SetGraphicsRootDescriptorTable(2,srv);commands->DrawInstanced(draw.count,1,0,0);
        }
        auto restoreColor=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        commands->ResourceBarrier(1,&restoreColor);
        if(msaa) {
            D3D12_RESOURCE_BARRIER resolve[]={Barrier(hudMsaaColor.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
                Barrier(f.display.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RESOLVE_DEST)};
            commands->ResourceBarrier(2,resolve);
            commands->ResolveSubresource(f.display.Get(),0,hudMsaaColor.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
            resolve[0]=Barrier(hudMsaaColor.Get(),D3D12_RESOURCE_STATE_RESOLVE_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            resolve[1]=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_RESOLVE_DEST,D3D12_RESOURCE_STATE_PRESENT);
            commands->ResourceBarrier(2,resolve);
        }
        if(captureEnabled) {
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 total;auto desc=f.display->GetDesc();
            Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&total);
            Buffer(f.displayCapture,total,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            auto b=Barrier(f.display.Get(),msaa?D3D12_RESOURCE_STATE_PRESENT:D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);commands->ResourceBarrier(1,&b);
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=f.display.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=f.displayCapture.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=footprint;
            commands->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            auto restore=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
            commands->ResourceBarrier(1,&restore);
        } else if(!msaa) {
            auto restore=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT);
            commands->ResourceBarrier(1,&restore);
        }
    }
    void ValidateHud(const wchar_t* scenePath,Frame& frame) {
        const std::wstring path=std::wstring(scenePath)+L".hud.bmp";
        FILE* file=nullptr;if(_wfopen_s(&file,path.c_str(),L"wb")||!file)throw std::runtime_error("HUD capture file open");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 total;auto desc=frame.display->GetDesc();
        Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&total);
        BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(BITMAPINFOHEADER);header.bfSize=header.bfOffBits+displayWidth*displayHeight*4;
        BITMAPINFOHEADER info{};info.biSize=sizeof info;info.biWidth=displayWidth;info.biHeight=-LONG(displayHeight);info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
        void* mapped=nullptr;D3D12_RANGE range{0,size_t(total)};HRESULT hr=frame.displayCapture->Map(0,&range,&mapped);
        if(FAILED(hr)){fclose(file);Check12(hr,"HUD capture map");}
        bool ok=fwrite(&header,sizeof header,1,file)==1&&fwrite(&info,sizeof info,1,file)==1;
        for(unsigned y=0;y<displayHeight;++y)ok=(fwrite(static_cast<char*>(mapped)+footprint.Offset+y*footprint.Footprint.RowPitch,displayWidth*4,1,file)==1)&&ok;
        frame.displayCapture->Unmap(0,nullptr);fclose(file);if(!ok)throw std::runtime_error("HUD capture write");
    }
