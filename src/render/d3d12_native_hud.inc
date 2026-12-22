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
    using HudVertex = BackgroundVertex;
    static_assert(sizeof(HudVertex)==28);
    struct HudDraw {unsigned first,count,texture;bool lines,sceneClip,textured;};
    struct HudFrame {
        ComPtr<ID3D12Resource> vertices;
        std::array<ComPtr<ID3D12Resource>,2> atlas,atlasUpload;
        scene_font::UploadStamp font;
        std::vector<HudDraw> draws;
        std::array<unsigned, BackgroundLayers> backgroundFirst{};
        ComPtr<ID3D12Resource> videoUpload;
    };
    std::array<HudFrame,3> hudFrames;
    ComPtr<ID3D12RootSignature> hudRoot;
    std::array<std::array<ComPtr<ID3D12PipelineState>,2>,4> hudPso;
    std::array<ComPtr<ID3D12PipelineState>,4> hudCopyPso;
    // The presentation target uses display pixels and the same coverage sample
    // count as the classic backbuffer. It is shared only on this serial queue.
    ComPtr<ID3D12Resource> hudOverlay, hudResolvedDisplay;
    unsigned hudOverlayWidth=0,hudOverlayHeight=0,hudOverlaySamples=0;
    bool hudOverlaySrgb=false;
    IDirect3DDevice9* hudResolveDevice=nullptr;
    uint64_t hudResolveAdapter=0,hudResolveReset=0;
    unsigned hudResolveWidth=0,hudResolveHeight=0,hudResolveSamples=0,hudResolveSceneIndex=~0u,hudResolveSceneWidth=0,hudResolveSceneHeight=0;
    bool hudResolveSrgb=false;

    ComPtr<ID3DBlob> hudVs, hudPs;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC HudPipeline() const {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=hudRoot.Get();
        p.VS={hudVs->GetBufferPointer(),hudVs->GetBufferSize()};p.PS={hudPs->GetBufferPointer(),hudPs->GetBufferSize()};
        p.SampleMask=UINT_MAX;p.NumRenderTargets=1;p.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;p.SampleDesc.Count=1;
        p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable=TRUE;
        auto& blend=p.BlendState.RenderTarget[0];blend.BlendEnable=TRUE;
        blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOp=D3D12_BLEND_OP_ADD;
        // Presentation overlays use the ordinary RGB factors for alpha too,
        // matching the classic pass with SEPARATEALPHABLENDENABLE=FALSE.
        blend.SrcBlendAlpha=D3D12_BLEND_SRC_ALPHA;blend.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        return p;
    }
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
        hudVs=Compile(kHudShader,"vs","vs_5_1");hudPs=Compile(kHudShader,"ps","ps_5_1");
        auto p=HudPipeline();
        auto& blend=p.BlendState.RenderTarget[0];
        for(unsigned sample=0;sample<4;++sample) {
            p.SampleDesc={1u<<sample,0};
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{p.RTVFormats[0],p.SampleDesc.Count,D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE,0};
            if(sample && (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&quality,sizeof quality)) || !quality.NumQualityLevels))continue;
            for(unsigned lines=0;lines<2;++lines) {
                p.PrimitiveTopologyType=lines?D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE:D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                p.RasterizerState.MultisampleEnable=sample && lines;
                Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&hudPso[sample][lines])),"native HUD PSO");
            }
            p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;p.RasterizerState.MultisampleEnable=FALSE;
            blend.BlendEnable=FALSE;
            Check12(Device()->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&hudCopyPso[sample])),"native HUD scene copy PSO");
            blend.BlendEnable=TRUE;
        }
    }
    void HudDescriptor(ID3D12Resource* resource,unsigned slot,bool opaque=false) {
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.Format=resource->GetDesc().Format;
        d.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;d.Texture2D.MipLevels=1;
        d.Shader4ComponentMapping=opaque ?
            D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0,1,2,D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1) :
            D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        auto h=srvs->GetCPUDescriptorHandleForHeapStart();h.ptr+=slot*srvStep;
        Device()->CreateShaderResourceView(resource,&d,h);
    }
    static void CopyOverlayTexture(Frame& f,ID3D12Resource* texture,ID3D12Resource* upload,
                                   const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint) {
        auto b=Barrier(texture,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);f.list->ResourceBarrier(1,&b);
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=texture;dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=upload;src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=footprint;
        f.list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        std::swap(b.Transition.StateBefore,b.Transition.StateAfter);f.list->ResourceBarrier(1,&b);
    }
    void UploadHudAtlas(IDirect3DTexture9* source,Frame& f,unsigned slot,unsigned index) {
        const unsigned descriptor=HudTextureStart+slot*HudTexturesPerFrame+index+1;
        if(!source){HudDescriptor(SceneTexture(nullptr, f).gpu.Get(),descriptor);return;}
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
        CopyOverlayTexture(f,texture.Get(),upload.Get(),footprint);
        f.hudAtlasBytes[index] = UINT64(old.Width)*old.Height*4;
        HudDescriptor(texture.Get(),descriptor);
    }
    scene_font::UploadStamp PrepareHud(MMDApp* app,Frame& f,unsigned slot,const float world[16]) {
        InitializeHud();auto& hud=hudFrames[slot];hud.draws.clear();
        HudDescriptor(f.color.Get(),HudTextureStart+slot*HudTexturesPerFrame);
        const float l=float(windowScene.left)-.5f,t=float(windowScene.top)-.5f;
        const float r=float(windowScene.right)-.5f,b=float(windowScene.bottom)-.5f;
        std::vector<HudVertex> vertices{{l,t,0,1,~0u,0,0},{r,t,0,1,~0u,1,0},{l,b,0,1,~0u,0,1},
            {l,b,0,1,~0u,0,1},{r,t,0,1,~0u,1,0},{r,b,0,1,~0u,1,1}};
        hud.draws.push_back({0,6,0,false,true,true});
        if (world && app->state.optflag[0] == 0 && app->PlaybackActive() == 0 &&
            app->state.frameCopyDialog == 0) {
            BoneAxisOverlayBatch axisBatch;
            CollectBoneOperationAxisOverlay(app, world, axisBatch);
            const auto appendAxis = [&](const std::vector<BoneAxisOverlayVertex>& src, bool lines) {
                if (src.empty()) return;
                const unsigned start = unsigned(vertices.size());
                vertices.reserve(start + src.size());
                for (const auto& v : src)
                    vertices.push_back({v.x, v.y, v.z, v.rhw, v.color, 0.f, 0.f});
                hud.draws.push_back({start, unsigned(src.size()), 0, lines, true, false});
            };
            appendAxis(axisBatch.triangles, false);
            appendAxis(axisBatch.lines, true);
        }
        PrepareBackground(*app,f,slot,vertices);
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
            buffer->Unlock();hud.draws.push_back({start,count,texture,lines,clip,!lines});
        };
        // The scene and untextured lines use descriptor 0. Only refresh
        // a DX9 atlas if a draw in this frame will bind its descriptor.
        const unsigned sprites=app->SpriteOverlayPrimitiveCount();
        if (sprites && app->SpriteOverlayVertices()) UploadHudAtlas(app->OverlayTexture(),f,slot,0);
        const unsigned first=std::min(sprites,app->hudSprites.first),end=first+std::min(sprites-first,app->hudSprites.count);
        append(app->SpriteOverlayVertices(),0,first*3,1,false,true);
        append(app->SpriteOverlayVertices(),first*3,(end-first)*3,1,false,false);
        append(app->SpriteOverlayVertices(),end*3,(sprites-end)*3,1,false,true);
        append(app->Renderer()->lineVertexBuffer,0,app->LineOverlayPrimitiveCount()*2,0,true,true);
        const unsigned text=app->TextOverlayPrimitiveCount();
        scene_font::UploadStamp pending{};
        if (text && app->OverlayVertices()) {
            auto* source = app->TextOverlayTexture();
            const scene_font::UploadStamp stamp{scene_font::Revision(source),
                classic_msaa::resetGeneration.load(std::memory_order_relaxed)};
            if (hud.atlas[1] && hud.font.Matches(stamp)) {
                HudDescriptor(hud.atlas[1].Get(),HudTextureStart+slot*HudTexturesPerFrame+2);
            } else {
                hud.font = {};
                UploadHudAtlas(source,f,slot,1);
                pending = stamp;
            }
        }
        append(app->OverlayVertices(),0,text*3,2,false,false);
        Upload(hud.vertices,vertices.data(),vertices.size()*sizeof(HudVertex));
        return pending;
    }
    void DrawRigidBodyDebug(MMDApp* app, ID3D12GraphicsCommandList* commands, Frame& f,
                            D3D12_CPU_DESCRIPTOR_HANDLE viewportRtv, const D3DMATRIX& wvp) {
        if (!app || app->state.rigidBodyDisplayEnabled != 1 || !rigidDebugPso || !gridRoot) return;
        PhysicsScene* scene = app->Physics();
        if (!scene || !scene->world) return;
        btDiscreteDynamicsWorld* world = scene->world;
        const int count = world->getNumCollisionObjects();
        if (count <= 0) return;

        struct RigidLineVertex { float x, y, z; uint32_t color; };
        std::vector<RigidLineVertex> verts;
        verts.reserve(static_cast<std::size_t>(count) * 96u);

        const auto emitLine = [&](const float m[16], float x0, float y0, float z0,
                                  float x1, float y1, float z1, uint32_t color) {
            const float wx0 = x0 * m[0] + y0 * m[4] + z0 * m[8] + m[12];
            const float wy0 = x0 * m[1] + y0 * m[5] + z0 * m[9] + m[13];
            const float wz0 = x0 * m[2] + y0 * m[6] + z0 * m[10] + m[14];
            const float wx1 = x1 * m[0] + y1 * m[4] + z1 * m[8] + m[12];
            const float wy1 = x1 * m[1] + y1 * m[5] + z1 * m[9] + m[13];
            const float wz1 = x1 * m[2] + y1 * m[6] + z1 * m[10] + m[14];
            verts.push_back({wx0, wy0, wz0, color});
            verts.push_back({wx1, wy1, wz1, color});
        };

        constexpr int kSegs = 16;
        constexpr float kPi = 3.14159265358979323846f;
        const auto emitCircle = [&](const float m[16], float r, float cy, int plane, uint32_t color) {
            for (int s = 0; s < kSegs; ++s) {
                const float a0 = (2.f * kPi * s) / kSegs;
                const float a1 = (2.f * kPi * (s + 1)) / kSegs;
                const float c0 = std::cos(a0) * r, s0 = std::sin(a0) * r;
                const float c1 = std::cos(a1) * r, s1 = std::sin(a1) * r;
                if (plane == 0) emitLine(m, c0, cy, s0, c1, cy, s1, color);       // XZ
                else if (plane == 1) emitLine(m, c0, cy + s0, 0, c1, cy + s1, 0, color); // XY
                else emitLine(m, 0, cy + s0, c0, 0, cy + s1, c1, color);          // YZ
            }
        };

        // Pass 0: dynamic rigid bodies (red), Pass 1: kinematic/static rigid bodies (yellow-green)
        for (int pass = 0; pass < 2; ++pass) {
            const uint32_t color = pass == 0 ? 0x00FF0000u : 0x009BFF00u;
            for (int i = 0; i < count; ++i) {
                btCollisionObject* object = world->getCollisionObjectArray()[i];
                btRigidBody* body = btRigidBody::upcast(object);
                if (!body || ((body->getInvMass() != 0.0f) != (pass == 0))) continue;
                const btCollisionShape* shape = physics_scale::BaseShape(body);
                if (!shape) continue;
                const int shapeType = shape->getShapeType();
                if (shapeType != SPHERE_SHAPE_PROXYTYPE &&
                    shapeType != BOX_SHAPE_PROXYTYPE &&
                    shapeType != CAPSULE_SHAPE_PROXYTYPE) continue;

                float m[16];
                if (!physics_scale::CollisionTransform(body, m))
                    body->getWorldTransform().getOpenGLMatrix(m);

                if (shapeType == SPHERE_SHAPE_PROXYTYPE) {
                    const float r = static_cast<const btSphereShape*>(shape)->getRadius();
                    emitCircle(m, r, 0.f, 0, color);
                    emitCircle(m, r, 0.f, 1, color);
                    emitCircle(m, r, 0.f, 2, color);
                } else if (shapeType == BOX_SHAPE_PROXYTYPE) {
                    const btVector3 e = static_cast<const btBoxShape*>(shape)->getHalfExtentsWithMargin();
                    const float hx = e.x(), hy = e.y(), hz = e.z();
                    const float cx[8] = {-hx, hx, hx, -hx, -hx, hx, hx, -hx};
                    const float cy[8] = {-hy, -hy, hy, hy, -hy, -hy, hy, hy};
                    const float cz[8] = {-hz, -hz, -hz, -hz, hz, hz, hz, hz};
                    static constexpr int edges[12][2] = {
                        {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
                    };
                    for (const auto& ed : edges)
                        emitLine(m, cx[ed[0]], cy[ed[0]], cz[ed[0]], cx[ed[1]], cy[ed[1]], cz[ed[1]], color);
                } else if (shapeType == CAPSULE_SHAPE_PROXYTYPE) {
                    const auto* cap = static_cast<const btCapsuleShape*>(shape);
                    const float r = cap->getRadius();
                    const float hh = cap->getHalfHeight();
                    emitCircle(m, r, hh, 0, color);
                    emitCircle(m, r, -hh, 0, color);
                    // 4 vertical side lines
                    emitLine(m, r, -hh, 0, r, hh, 0, color);
                    emitLine(m, -r, -hh, 0, -r, hh, 0, color);
                    emitLine(m, 0, -hh, r, 0, hh, r, color);
                    emitLine(m, 0, -hh, -r, 0, hh, -r, color);
                    // Top and bottom hemisphere arcs (XY & YZ)
                    constexpr int halfSegs = kSegs / 2;
                    for (int s = 0; s < halfSegs; ++s) {
                        const float a0 = (kPi * s) / halfSegs;
                        const float a1 = (kPi * (s + 1)) / halfSegs;
                        const float c0 = std::cos(a0) * r, s0 = std::sin(a0) * r;
                        const float c1 = std::cos(a1) * r, s1 = std::sin(a1) * r;
                        emitLine(m, c0, hh + s0, 0, c1, hh + s1, 0, color);
                        emitLine(m, 0, hh + s0, c0, 0, hh + s1, c1, color);
                        emitLine(m, c0, -hh - s0, 0, c1, -hh - s1, 0, color);
                        emitLine(m, 0, -hh - s0, c0, 0, -hh - s1, c1, color);
                    }
                }
            }
        }
        if (verts.empty()) return;

        Upload(f.rigidDebugVertices, verts.data(), verts.size() * sizeof(RigidLineVertex));
        D3D12_VIEWPORT vp{0.f, 0.f, float(width), float(height), 0.f, 1.f};
        D3D12_RECT sc{0, 0, LONG(width), LONG(height)};
        commands->RSSetViewports(1, &vp);
        commands->RSSetScissorRects(1, &sc);
        commands->OMSetRenderTargets(1, &viewportRtv, FALSE, nullptr);
        commands->SetPipelineState(rigidDebugPso.Get());
        commands->SetGraphicsRootSignature(gridRoot.Get());
        commands->SetGraphicsRootShaderResourceView(0, f.rigidDebugVertices->GetGPUVirtualAddress());
        commands->SetGraphicsRoot32BitConstants(1, 16, &wvp, 0);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        commands->DrawInstanced(static_cast<UINT>(verts.size()), 1, 0, 0);
    }

    void DrawHud(MMDApp* app,ID3D12GraphicsCommandList* commands,Frame& f,unsigned slot,bool timingDisplayCapture) {
        auto& hud=hudFrames[slot];
        if(hud.draws.empty())return;
        // AA owns the committed presentation choice. Postprocess algorithms
        // retain it even if no successful frame occurred between selections.
        const auto& aa=app->antialiasing;
        const unsigned requested=aa.presentationSamples>=2?aa.presentationSamples:1;
        unsigned index=requested>=8?3:requested>=4?2:requested>=2?1:0;
        while(index&&!hudCopyPso[index])--index;
        const unsigned samples=1u<<index;
        // A failed calibration is indeterminate. Retry it only at an actual
        // size, sample, adapter or asset-device boundary, never every frame.
        auto* resolveDevice=app->Renderer()->device;
        const auto resolveAdapter=processor::ActualRenderer().adapterId;
        const auto resolveReset=classic_msaa::resetGeneration.load(std::memory_order_relaxed);
        if(hudResolveDevice!=resolveDevice || hudResolveAdapter!=resolveAdapter || hudResolveReset!=resolveReset ||
            hudResolveWidth!=displayWidth || hudResolveHeight!=displayHeight || hudResolveSamples!=samples || hudResolveSceneIndex!=sampleIndex || hudResolveSceneWidth!=width || hudResolveSceneHeight!=height) {
            hudResolveDevice=resolveDevice;hudResolveAdapter=resolveAdapter;hudResolveReset=resolveReset;
            hudResolveWidth=displayWidth;hudResolveHeight=displayHeight;hudResolveSamples=samples;hudResolveSceneIndex=sampleIndex;hudResolveSceneWidth=width;hudResolveSceneHeight=height;
            hudResolveSrgb=index && (index==sampleIndex?useSrgbResolve:UseSrgbDisplayResolve(resolveDevice,index));
        }
        const bool srgb=index && (index==sampleIndex?useSrgbResolve:hudResolveSrgb);
        if(hudOverlay && (hudOverlayWidth!=displayWidth || hudOverlayHeight!=displayHeight || hudOverlaySamples!=samples || hudOverlaySrgb!=srgb || samples==1)) {
            WaitAll();hudOverlay.Reset();hudResolvedDisplay.Reset();
        }
        if(samples>1 && !hudOverlay) {
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width=displayWidth;d.Height=displayHeight;d.DepthOrArraySize=d.MipLevels=1;
            d.Format=srgb?DXGI_FORMAT_B8G8R8A8_TYPELESS:DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc={samples,0};d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{};clear.Format=DXGI_FORMAT_B8G8R8A8_UNORM;clear.Color[3]=1;
            Check12(Device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&clear,IID_PPV_ARGS(&hudOverlay)),"native HUD presentation color");
            auto handle=rtvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=10*rtvStep;
            D3D12_RENDER_TARGET_VIEW_DESC view{};view.Format=clear.Format;view.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2DMS;
            Device()->CreateRenderTargetView(hudOverlay.Get(),&view,handle);
            if(srgb) {
                d.SampleDesc={1,0};d.Format=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;d.Flags=D3D12_RESOURCE_FLAG_NONE;
                Check12(Device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RESOLVE_DEST,nullptr,IID_PPV_ARGS(&hudResolvedDisplay)),"native HUD presentation resolve");
            }
            hudOverlayWidth=displayWidth;hudOverlayHeight=displayHeight;hudOverlaySamples=samples;hudOverlaySrgb=srgb;
        }
        static const int hudTrace=[] {char value[2]{};return GetEnvironmentVariableA("MIKUMIKUSTUDIO_TRACE_HUD_AA",value,sizeof value)>0?int(value[0]-'0'):0;}();
        if(hudTrace) {
            static LONG count=0;
            if(hudTrace>1 || (InterlockedIncrement(&count)%60)==1)
                runtime_log::Trace("HUDAA enabled=%d algorithm=%u original=%u sceneSamples=%u requested=%u classicQuality=%u hudSamples=%u displaySamples=%u srgb=%d draws=%u",
                    int(aa.enabled),unsigned(aa.algorithm),aa.originalSamples,1u<<sampleIndex,requested,aa.presentationQuality,
                    hudOverlay?hudOverlay->GetDesc().SampleDesc.Count:f.display->GetDesc().SampleDesc.Count,
                    f.display->GetDesc().SampleDesc.Count,int(srgb),unsigned(hud.draws.size()));
        }
        auto colorBarrier=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        commands->ResourceBarrier(1,&colorBarrier);
        auto displayBarrier=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);
        if(samples==1)commands->ResourceBarrier(1,&displayBarrier);
        ID3D12DescriptorHeap* heaps[]={srvs.Get()};commands->SetDescriptorHeaps(1,heaps);
        commands->SetGraphicsRootSignature(hudRoot.Get());commands->SetGraphicsRootShaderResourceView(0,hud.vertices->GetGPUVirtualAddress());
        float screen[8]={float(windowFrame.left),float(windowFrame.top),2.f/displayWidth,-2.f/displayHeight,1,0,0,0};
        const D3D12_RECT frame{0,0,LONG(displayWidth),LONG(displayHeight)};
        const D3D12_RECT scene{windowScene.left-windowFrame.left,windowScene.top-windowFrame.top,
            windowScene.right-windowFrame.left,windowScene.bottom-windowFrame.top};
        auto displayTarget=rtvs->GetCPUDescriptorHandleForHeapStart();displayTarget.ptr+=(slot+6)*rtvStep;
        const auto selectDraw=[&](const D3D12_RECT& scissor,bool lines,bool textured,unsigned texture,unsigned first) {
            commands->IASetPrimitiveTopology(lines?D3D_PRIMITIVE_TOPOLOGY_LINELIST:D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commands->RSSetScissorRects(1,&scissor);
            screen[4]=(lines || !textured)?0.f:1.f;screen[5]=float(first);
            commands->SetGraphicsRoot32BitConstants(1,8,screen,0);
            auto srv=srvs->GetGPUDescriptorHandleForHeapStart();
            srv.ptr+=size_t(texture==HudOverlaySrv?HudOverlaySrv:HudTextureStart+slot*HudTexturesPerFrame+texture)*srvStep;
            commands->SetGraphicsRootDescriptorTable(2,srv);
        };
        auto target=displayTarget;
        if(samples>1) {target=rtvs->GetCPUDescriptorHandleForHeapStart();target.ptr+=10*rtvStep;}
        const float black[4]={0,0,0,1};commands->ClearRenderTargetView(target,black,0,nullptr);
        commands->OMSetRenderTargets(1,&target,FALSE,nullptr);
        D3D12_VIEWPORT viewport{0,0,float(displayWidth),float(displayHeight),0,1};commands->RSSetViewports(1,&viewport);
        commands->SetPipelineState(hudCopyPso[index].Get());
        selectDraw(scene,false,true,0,hud.draws[0].first);
        commands->DrawInstanced(hud.draws[0].count,1,0,0);
        for(size_t i=1;i<hud.draws.size();++i) {
            const auto& draw=hud.draws[i];commands->SetPipelineState(hudPso[index][draw.lines?1:0].Get());
            selectDraw(draw.sceneClip?scene:frame,draw.lines,draw.textured,draw.texture,draw.first);
            commands->DrawInstanced(draw.count,1,0,0);
        }
        if(samples>1) {
            auto resolve=Barrier(hudOverlay.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RESOLVE_SOURCE);commands->ResourceBarrier(1,&resolve);
            if(srgb) {
                commands->ResolveSubresource(hudResolvedDisplay.Get(),0,hudOverlay.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
                AaCopyResource(commands,f.display.Get(),hudResolvedDisplay.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RESOLVE_DEST);
            } else {
                auto destination=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RESOLVE_DEST);commands->ResourceBarrier(1,&destination);
                commands->ResolveSubresource(f.display.Get(),0,hudOverlay.Get(),0,DXGI_FORMAT_B8G8R8A8_UNORM);
                std::swap(destination.Transition.StateBefore,destination.Transition.StateAfter);commands->ResourceBarrier(1,&destination);
            }
            std::swap(resolve.Transition.StateBefore,resolve.Transition.StateAfter);commands->ResourceBarrier(1,&resolve);
        }
        auto restoreColor=Barrier(f.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        commands->ResourceBarrier(1,&restoreColor);
        auto toPresent=Barrier(f.display.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT);
        if(samples==1)commands->ResourceBarrier(1,&toPresent);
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
