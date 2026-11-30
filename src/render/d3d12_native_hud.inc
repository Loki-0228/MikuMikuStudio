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
        unsigned overlayFirst=0,overlayCount=0;
    };
    std::array<HudFrame,3> hudFrames;
    ComPtr<ID3D12RootSignature> hudRoot;
    std::array<ComPtr<ID3D12PipelineState>,2> hudPso;
    // Blends the supersampled overlay over the composited scene. The overlay
    // target stores premultiplied colour because every sprite blends into a
    // transparent clear, so this quad uses ONE / INV_SRC_ALPHA.
    ComPtr<ID3D12PipelineState> hudPsoComposite;
    // One overlay target is enough: every frame submits to the same graphics
    // queue, so a later frame cannot overwrite it while an earlier HUD pass is
    // still reading it. It is released when the viewport is resized.
    static constexpr unsigned kHudSuperSample=2;
    ComPtr<ID3D12Resource> hudOverlay;
    unsigned hudOverlayWidth=0,hudOverlayHeight=0;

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
        blend.SrcBlend=D3D12_BLEND_ONE;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&hudPsoComposite)),"native HUD overlay PSO");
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
        // The whole-frame quad that downsamples the supersampled overlay.
        const unsigned overlayFirst=unsigned(vertices.size());
        const float fl=float(windowFrame.left)-.5f,ft=float(windowFrame.top)-.5f;
        const float fr=float(windowFrame.right)-.5f,fb=float(windowFrame.bottom)-.5f;
        vertices.insert(vertices.end(),{{fl,ft,0,1,~0u,0,0},{fr,ft,0,1,~0u,1,0},{fl,fb,0,1,~0u,0,1},
            {fl,fb,0,1,~0u,0,1},{fr,ft,0,1,~0u,1,0},{fr,fb,0,1,~0u,1,1}});
        hud.overlayFirst=overlayFirst;hud.overlayCount=6;
        Upload(hud.vertices,vertices.data(),vertices.size()*sizeof(HudVertex));
    }
    void DrawHud(MMDApp* app,ID3D12GraphicsCommandList* commands,Frame& f,unsigned slot,bool timingDisplayCapture) {
        auto& hud=hudFrames[slot];
        if(hud.draws.empty())return;
        // The batch is the composited scene quad followed by the vector overlay:
        // line segments and texture sprites (the bone markers are sprites from
        // the overlay atlas). Coverage MSAA only antialiases geometry edges, so
        // the sprite texel edges kept their steps whatever the sample count.
        // Composite the scene at display resolution, draw the overlay at
        // kHudSuperSample times the size, then downsample it over the scene so
        // lines, sprite alpha edges and glyphs all average into display pixels.
        const unsigned overlayScale=kHudSuperSample;
        static const bool hudTrace = [] {
            char value[2]{};
            return GetEnvironmentVariableA("MIKUMIKUSTUDIO_TRACE_HUD_AA", value, sizeof value) > 0 && value[0] != '0';
        }();
        if (hudTrace) {
            static LONG hudTraceCount = 0;
            if ((InterlockedIncrement(&hudTraceCount) % 60) == 1)
                runtime_log::Trace("HUDAA enabled=%d algorithm=%u original=%u sceneSamples=%u overlay=%ux draws=%u",
                    int(app->antialiasing.enabled), unsigned(app->antialiasing.algorithm),
                    app->antialiasing.originalSamples, sampleIndex, overlayScale, unsigned(hud.draws.size()));
        }
        const unsigned overlayWidth=displayWidth*overlayScale,overlayHeight=displayHeight*overlayScale;
        if(overlayWidth&&overlayHeight&&(!hudOverlay||hudOverlayWidth!=overlayWidth||hudOverlayHeight!=overlayHeight)) {
            if(hudOverlay){WaitAll();hudOverlay.Reset();}
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width=overlayWidth;d.Height=overlayHeight;d.DepthOrArraySize=d.MipLevels=1;
            d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{};clear.Format=d.Format;clear.Color[3]=0;
            Check12(Device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&clear,IID_PPV_ARGS(&hudOverlay)),"native HUD overlay color");
            auto handle=rtvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=10*rtvStep;
            Device()->CreateRenderTargetView(hudOverlay.Get(),nullptr,handle);
            HudDescriptor(hudOverlay.Get(),HudOverlaySrv);
            hudOverlayWidth=overlayWidth;hudOverlayHeight=overlayHeight;
        }
        auto colorBarrier=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        commands->ResourceBarrier(1,&colorBarrier);
        auto displayBarrier=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);
        commands->ResourceBarrier(1,&displayBarrier);
        ID3D12DescriptorHeap* heaps[]={srvs.Get()};commands->SetDescriptorHeaps(1,heaps);
        commands->SetGraphicsRootSignature(hudRoot.Get());commands->SetGraphicsRootShaderResourceView(0,hud.vertices->GetGPUVirtualAddress());
        float screen[8]={float(windowFrame.left),float(windowFrame.top),2.f/displayWidth,-2.f/displayHeight,1,0,0,0};
        const D3D12_RECT frame{0,0,LONG(displayWidth),LONG(displayHeight)};
        const D3D12_RECT scene{windowScene.left-windowFrame.left,windowScene.top-windowFrame.top,
            windowScene.right-windowFrame.left,windowScene.bottom-windowFrame.top};
        auto displayTarget=rtvs->GetCPUDescriptorHandleForHeapStart();displayTarget.ptr+=(slot+6)*rtvStep;
        const auto selectDraw=[&](const D3D12_RECT& scissor,bool lines,unsigned texture,unsigned first) {
            commands->IASetPrimitiveTopology(lines?D3D_PRIMITIVE_TOPOLOGY_LINELIST:D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commands->RSSetScissorRects(1,&scissor);
            screen[4]=lines?0.f:1.f;screen[5]=float(first);
            commands->SetGraphicsRoot32BitConstants(1,8,screen,0);
            auto srv=srvs->GetGPUDescriptorHandleForHeapStart();
            srv.ptr+=size_t(texture==HudOverlaySrv?HudOverlaySrv:HudTextureStart+slot*HudTexturesPerFrame+texture)*srvStep;
            commands->SetGraphicsRootDescriptorTable(2,srv);
        };
        const float black[4]={0,0,0,1};commands->ClearRenderTargetView(displayTarget,black,0,nullptr);
        commands->OMSetRenderTargets(1,&displayTarget,FALSE,nullptr);
        D3D12_VIEWPORT viewport{0,0,float(displayWidth),float(displayHeight),0,1};commands->RSSetViewports(1,&viewport);
        commands->SetPipelineState(hudPso[0].Get());
        selectDraw(scene,false,0,hud.draws[0].first);
        commands->DrawInstanced(hud.draws[0].count,1,0,0);
        if(hudOverlay&&hud.overlayCount) {
            auto overlayTarget=rtvs->GetCPUDescriptorHandleForHeapStart();overlayTarget.ptr+=10*rtvStep;
            const float transparent[4]={0,0,0,0};commands->ClearRenderTargetView(overlayTarget,transparent,0,nullptr);
            commands->OMSetRenderTargets(1,&overlayTarget,FALSE,nullptr);
            D3D12_VIEWPORT overlayViewport{0,0,float(overlayWidth),float(overlayHeight),0,1};commands->RSSetViewports(1,&overlayViewport);
            const D3D12_RECT overlayFrame{0,0,LONG(overlayWidth),LONG(overlayHeight)};
            const D3D12_RECT overlayScene{scene.left*LONG(overlayScale),scene.top*LONG(overlayScale),
                scene.right*LONG(overlayScale),scene.bottom*LONG(overlayScale)};
            for(size_t i=1;i<hud.draws.size();++i) {
                const auto& draw=hud.draws[i];
                commands->SetPipelineState(hudPso[draw.lines?1:0].Get());
                selectDraw(draw.sceneClip?overlayScene:overlayFrame,draw.lines,draw.texture,draw.first);
                commands->DrawInstanced(draw.count,1,0,0);
            }
            auto toShader=Barrier(hudOverlay.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commands->ResourceBarrier(1,&toShader);
            commands->OMSetRenderTargets(1,&displayTarget,FALSE,nullptr);
            commands->RSSetViewports(1,&viewport);
            commands->SetPipelineState(hudPsoComposite.Get());
            selectDraw(frame,false,HudOverlaySrv,hud.overlayFirst);
            commands->DrawInstanced(hud.overlayCount,1,0,0);
            auto toTarget=Barrier(hudOverlay.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            commands->ResourceBarrier(1,&toTarget);
        }
        auto restoreColor=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        commands->ResourceBarrier(1,&restoreColor);
        auto toPresent=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT);
        commands->ResourceBarrier(1,&toPresent);
        if(captureEnabled || timingDisplayCapture) {
            if (timingDisplayCapture) {
                f.timingDisplayCapture = true;
                f.timedDisplayFrame = windowFrame;
                f.timedDisplayScene = windowScene;
            }
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 total;auto desc=f.display->GetDesc();
            Device()->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&total);
            if (timingDisplayCapture) {
                f.timedDisplayFootprint = footprint;
                f.timedDisplayBytes = total;
            }
            Buffer(f.displayCapture,total,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
            auto b=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_SOURCE);commands->ResourceBarrier(1,&b);
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=f.display.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=f.displayCapture.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=footprint;
            commands->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            auto restore=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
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
