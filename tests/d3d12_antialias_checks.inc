// Record a real viewport pass against the real device and read its depth back.
// Only callback registration is intercepted; all render/copy commands use D3D12.
struct DepthProbe {
    inline static DepthProbe* active=nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback, zplot;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT width=0,height=0,calls=0;
    std::string error;
    DepthProbe() {
        Check(MH_Initialize()==MH_OK,"initialize owned viewport callback probe");active=this;
        Check(MH_CreateHook(reinterpret_cast<void*>(&plugins::HasDx12ViewportPass),reinterpret_cast<void*>(&Has),nullptr)==MH_OK,"register viewport availability probe");
        Check(MH_CreateHook(reinterpret_cast<void*>(&plugins::RecordDx12ViewportPass),reinterpret_cast<void*>(&Record),nullptr)==MH_OK,"register depth readback callback");
        Check(MH_EnableHook(reinterpret_cast<void*>(&plugins::HasDx12ViewportPass))==MH_OK,"enable viewport availability probe");
        Check(MH_EnableHook(reinterpret_cast<void*>(&plugins::RecordDx12ViewportPass))==MH_OK,"enable depth readback callback");
    }
    ~DepthProbe() {
        WaitD3D12Native();
        for(auto function:{reinterpret_cast<void*>(&plugins::HasDx12ViewportPass),reinterpret_cast<void*>(&plugins::RecordDx12ViewportPass)}){MH_DisableHook(function);MH_RemoveHook(function);}
        MH_Uninitialize();active=nullptr;
    }
    static bool Has() noexcept {return true;}
    static std::int32_t Record(const MmsDx12ViewportFrameV1& frame) noexcept {
        auto& self=*active;
        try {
            // The projection fixture can also read the selected ZPlot target
            // after all material scripts and stock draws have completed.
            auto* source = self.zplot ? self.zplot.Get() : frame.depth;
            const auto desc = source->GetDesc();
            const auto format = self.zplot ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_TYPELESS;
            Check(desc.SampleDesc.Count == 1 && desc.Format == format, "single-sample depth readback format");
            const auto state = self.zplot ?
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE :
                D3D12_RESOURCE_STATE_DEPTH_WRITE;
            UINT64 bytes;frame.device->GetCopyableFootprints(&desc,0,1,0,&self.footprint,nullptr,nullptr,&bytes);
            D3D12_RESOURCE_DESC buffer{};buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;buffer.Width=bytes;
            buffer.Height=1;buffer.DepthOrArraySize=1;buffer.MipLevels=1;buffer.SampleDesc.Count=1;buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;self.readback.Reset();
            Hr(frame.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&self.readback)),"allocate plugin depth readback");
            Check(frame.retain(frame.lifetime,self.readback.Get())==MMS_OK,"retain plugin depth readback through submission");
            D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition={source,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,state,D3D12_RESOURCE_STATE_COPY_SOURCE};
            frame.commands->ResourceBarrier(1,&barrier);
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=source;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=self.readback.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=self.footprint;
            frame.commands->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);frame.commands->ResourceBarrier(1,&barrier);
            self.width=static_cast<UINT>(desc.Width);self.height=desc.Height;++self.calls;return MMS_OK;
        }catch(const std::exception& e){self.error=e.what();return MMS_E_NOT_READY;}
    }
    std::vector<float> ReadPixels() {
        Check(error.empty() && calls && readback && width && height, "viewport depth is available");
        std::vector<float> pixels(size_t(width) * height);
        void* data;
        Hr(readback->Map(0, nullptr, &data), "map the complete viewport depth");
        const auto* start = static_cast<const char*>(data) + footprint.Offset;
        for (UINT y = 0; y < height; ++y)
            std::memcpy(pixels.data() + size_t(y) * width, start + size_t(y) * footprint.Footprint.RowPitch,
                        size_t(width) * sizeof(float));
        D3D12_RANGE empty{0, 0};
        readback->Unmap(0, &empty);
        Check(std::all_of(pixels.begin(), pixels.end(), [](float z) { return z >= 0 && z <= 1; }),
              "depth values stay in normalized range");
        return pixels;
    }
    void WriteDepth(const fs::path& file, float expectedCenter = .2f) {
        const auto pixels = ReadPixels();
        Check(pixels.front() == 1.f && std::abs(pixels[size_t(height/2) * width + width/2] - expectedCenter) < .0001f,
              "full viewport depth preserves background and nearest surface");
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size() * sizeof(float));
        out.close();
        Check(bool(out), "write lossless viewport depth for cross-build comparison");
    }
    void Verify(float expectedCenter = .2f) {
        Check(error.empty()&&calls&&readback,"viewport callback recorded successfully");
        void* data;Hr(readback->Map(0,nullptr,&data),"read actual plugin depth");
        const auto* row=reinterpret_cast<const float*>(static_cast<const char*>(data)+footprint.Offset+(height/2)*footprint.Footprint.RowPitch);
        const float center=row[width/2];D3D12_RANGE empty{0,0};readback->Unmap(0,&empty);
        Check(std::abs(center-expectedCenter)<.0001f,"plugin depth resolve preserves nearest surface");
    }
};

// Odd dimensions move texel centers at each reduction. Use the original D3D9
// auto-generated chain at the same pixel centers and UV derivatives as DX12.
DWORD ReferenceMipCenter(IDirect3DDevice9* device, IDirect3DTexture9* texture, const fs::path& capture) {
    using Microsoft::WRL::ComPtr;
    std::ifstream stream(capture, std::ios::binary);
    BITMAPINFOHEADER info{};
    stream.seekg(sizeof(BITMAPFILEHEADER));
    stream.read(reinterpret_cast<char*>(&info), sizeof info);
    Check(bool(stream) && info.biWidth > 0 && info.biHeight < 0, "read mip capture dimensions");
    const UINT w = info.biWidth, h = -info.biHeight;
    ComPtr<IDirect3DStateBlock9> state;
    ComPtr<IDirect3DSurface9> oldTarget, oldDepth, target, readback;
    Hr(device->CreateStateBlock(D3DSBT_ALL, &state), "save DX9 sampler and render state");
    Hr(device->GetRenderTarget(0, &oldTarget), "save DX9 color target");
    const auto depthResult = device->GetDepthStencilSurface(&oldDepth);
    if (depthResult != D3DERR_NOTFOUND) Hr(depthResult, "save DX9 depth");
    Hr(device->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, nullptr),
       "create DX9 mip reference");
    Hr(device->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &readback, nullptr),
       "create DX9 mip readback");
    Hr(device->SetDepthStencilSurface(nullptr), "unbind DX9 depth");
    Hr(device->SetRenderTarget(0, target.Get()), "bind DX9 mip target");
    Hr(device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1), "set DX9 screen vertex format");
    Hr(device->SetRenderState(D3DRS_ZENABLE, FALSE), "disable depth for mip sample");
    Hr(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE), "disable culling for mip sample");
    Hr(device->SetTexture(0, texture), "bind original automatic mip chain");
    Hr(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), "sample texture color");
    Hr(device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE), "select texture");
    for (auto filter : {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER})
        Hr(device->SetSamplerState(0, filter, D3DTEXF_LINEAR), "match trilinear sampling");
    struct Vertex { float x, y, z, rhw, u, v; };
    // Stock DX12 uses a +0.5 viewport origin to match integer DX9 centers.
    const float right = float(w), bottom = float(h);
    const Vertex quad[] = {{0, 0, 0, 1, 0, 64}, {right, 0, 0, 1, 64, 64},
                           {0, bottom, 0, 1, 0, 0}, {right, bottom, 0, 1, 64, 0}};
    Hr(device->BeginScene(), "begin DX9 mip reference");
    Hr(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)), "draw DX9 mip reference");
    Hr(device->EndScene(), "end DX9 mip reference");
    Hr(device->SetRenderTarget(0, oldTarget.Get()), "restore DX9 color target");
    Hr(device->SetDepthStencilSurface(oldDepth.Get()), "restore DX9 depth");
    Hr(state->Apply(), "restore DX9 render state");
    Hr(device->GetRenderTargetData(target.Get(), readback.Get()), "read DX9 mip reference");
    D3DLOCKED_RECT lock{};
    Hr(readback->LockRect(&lock, nullptr, D3DLOCK_READONLY), "lock DX9 mip reference");
    const auto* row = static_cast<const char*>(lock.pBits) + (h / 2) * lock.Pitch;
    const DWORD pixel = reinterpret_cast<const DWORD*>(row)[w / 2];
    Hr(readback->UnlockRect(), "unlock DX9 mip reference");
    return pixel;
}

void CheckMipProbeState(IDirect3DDevice9* device, IDirect3DTexture9* texture) {
    using Microsoft::WRL::ComPtr;
    Check(!classic_mips::NeedsProbe(128, 128) && !classic_mips::NeedsProbe(9, 1) &&
          !classic_mips::NeedsProbe(6, 2), "skip ordinary linear mip chains");
    Check(classic_mips::NeedsProbe(62, 30) && classic_mips::NeedsProbe(1, 9) &&
          classic_mips::NeedsProbe(64, 31), "detect odd axes including later levels");
    ComPtr<IDirect3DStateBlock9> state;
    ComPtr<IDirect3DSurface9> target, restored;
    ComPtr<IDirect3DVertexDeclaration9> declaration, original;
    DWORD originalFvf{};
    Hr(device->CreateStateBlock(D3DSBT_ALL, &state), "save mip test state");
    Hr(device->GetRenderTarget(0, &target), "save mip test color target");
    Hr(device->GetVertexDeclaration(&original), "save mip test declaration");
    Hr(device->GetFVF(&originalFvf), "save mip test vertex format");
    Hr(device->SetVertexDeclaration(nullptr), "start mip measurement without vertex declaration");
    Hr(device->SetTexture(0, texture), "set caller texture");
    Hr(device->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, 2), "set caller sampler");
    const D3DVIEWPORT9 viewport{1, 2, 16, 32, .25f, .75f};
    Hr(device->SetViewport(&viewport), "set caller viewport");
    const auto ordinal = processor::ActualRenderer().adapterOrdinal;
    (void)classic_mips::MeasureWideFilter(device, ordinal);
    DWORD fvf{}, level{};
    ComPtr<IDirect3DBaseTexture9> bound;
    D3DVIEWPORT9 after{};
    Hr(device->GetRenderTarget(0, &restored), "read restored target");
    Hr(device->GetViewport(&after), "read restored viewport");
    Hr(device->GetVertexDeclaration(&declaration), "read restored declaration");
    Hr(device->GetFVF(&fvf), "read restored vertex format");
    Hr(device->GetTexture(0, &bound), "read restored texture");
    Hr(device->GetSamplerState(0, D3DSAMP_MAXMIPLEVEL, &level), "read restored sampler");
    Check(restored.Get() == target.Get() && !std::memcmp(&viewport, &after, sizeof(after)) &&
          !declaration && !fvf && bound.Get() == texture && level == 2, "mip measurement preserves the DX9 caller");
    Hr(device->BeginScene(), "begin caller scene");
    Check(!classic_mips::MeasureWideFilter(device, ordinal).has_value(), "mip probe declines an active scene");
    Hr(device->EndScene(), "caller still owns its scene");
    Hr(state->Apply(), "restore mip test state");
    Hr(originalFvf ? device->SetFVF(originalFvf) : device->SetVertexDeclaration(original.Get()),
       "restore mip test vertex format");
}

void MipChecks(Host& host,Geometry& geometry,const fs::path& output) {
    ShutdownD3D12Native();host.app->antialiasing.enabled=false;
    for(auto& vertex:geometry.vertices){vertex.uv[0]=(vertex.position[0]+1)*32;vertex.uv[1]=(vertex.position[1]+1)*32;}
    model_vertex_cache::Forget(reinterpret_cast<unsigned char*>(geometry.record.get()));
    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
    Hr(host.device->CreateTexture(64,64,0,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr),"create complete source mip chain");
    Check(texture->GetLevelCount()==7,"source texture exposes seven mips");
    for(unsigned level=0;level<texture->GetLevelCount();++level) {
        D3DLOCKED_RECT rect{};D3DSURFACE_DESC desc{};Hr(texture->GetLevelDesc(level,&desc),"read source mip size");
        Hr(texture->LockRect(level,&rect,nullptr,0),"fill source mip");
        for(unsigned y=0;y<desc.Height;++y)std::fill_n(reinterpret_cast<DWORD*>(static_cast<char*>(rect.pBits)+y*rect.Pitch),desc.Width,level?0xff00ff00u:0xffff0000u);
        texture->UnlockRect(level);
    }
    wcscpy_s(geometry.materials[0].texturePath,L"owned-mip-fixture");
    auto& entry=host.renderer->resourcePool[0];entry.heapBuffer=_wcsdup(L"owned-mip-fixture");entry.comObject=texture.Detach();
    const DWORD center=Capture(host,output/L"mip-chain.bmp");
    Check(((center>>8)&255)>240&&((center>>16)&255)<8,"minification samples uploaded green mips instead of red mip zero");
    ShutdownD3D12Native();entry.comObject->Release();entry.comObject=nullptr;
    const auto automatic = [&](UINT width, UINT height, UINT stripe, const wchar_t* name) {
        Hr(host.device->CreateTexture(width, height, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8,
            D3DPOOL_MANAGED, &texture, nullptr), "create source with hidden automatic mips");
        Check(texture->GetLevelCount() == 1, "D3D9 exposes only mip zero for automatic chain");
        D3DLOCKED_RECT rect{};
        Hr(texture->LockRect(0, &rect, nullptr, 0), "fill automatic mip source");
        for (UINT y = 0; y < height; ++y) {
            auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(rect.pBits) + y * rect.Pitch);
            for (UINT x = 0; x < width; ++x) {
                if (!stripe) row[x] = (x+y)%2 ? 0xffffffffu : 0xff000000u;
                else row[x] = D3DCOLOR_XRGB(((x / stripe) & 1) * 255, ((y / stripe) & 1) * 255,
                                            x * 255 / (width - 1));
            }
        }
        Hr(texture->UnlockRect(0), "publish automatic mip source");
        if (!stripe) CheckMipProbeState(host.device, texture.Get());
        entry.comObject = texture.Get();
        const auto image = output / name;
        const DWORD reduced = Capture(host, image);
        const DWORD reference = ReferenceMipCenter(host.device, texture.Get(), image);
        std::printf("automatic mips %ux%u DX9=%06x DX12=%06x\n", width, height,
                    unsigned(reference & 0xffffff), unsigned(reduced & 0xffffff));
        for (unsigned shift : {0u, 8u, 16u}) {
            const int expected = (reference >> shift) & 255;
            if (!stripe) Check(expected > 64 && expected < 192, "DX9 checker minification samples a filtered mip");
            Check(std::abs(int((reduced >> shift) & 255) - expected) < 5, "odd-sized automatic mips match DX9");
        }
        entry.comObject = nullptr;
        texture.Reset();
    };
    automatic(63, 31, 0, L"autogen-mip-chain.bmp");
    automatic(64, 31, 1, L"autogen-mip-mixed.bmp");
    // The first even reduction leaves 31x15 with single-texel stripes.
    automatic(62, 30, 2, L"autogen-mip-late-odd.bmp");
    ShutdownD3D12Native();free(entry.heapBuffer);entry={};geometry.materials[0].texturePath[0]=0;
}

template<class ReadPixels>
void SilhouetteChecks(Host& host,Geometry& geometry,const fs::path& output,const ReadPixels& pixels) {
    auto& app=*host.app;
    auto& settings=app.antialiasing;
    settings.enabled=false;
    app.EditMode()=ViewportEditMode::None;
    app.state.blackBackgroundEnabled=0;
    // The identity projection below is orthographic. Select the matching
    // distance law on the CPU skinner as well as on the packed DX12 scene.
    app.CameraPerspective()=1;
    geometry.Set(true,false);
    std::swap(geometry.indices[8],geometry.indices[10]); // opposite winding for the shell
    // Keep the fitted shell within the identity projection's far plane.
    // Its back face moves from .30 to roughly .85 at this edge scale.
    geometry.record->edgeScale=14.f;
    geometry.materials[0].doubleSided=1; // PMD material outline flag
    geometry.materials[0].diffuse[3]=1;
    using Microsoft::WRL::ComPtr;
    ComPtr<IDirect3DVertexBuffer9> body,edge;
    ComPtr<IDirect3DIndexBuffer9> indices;
    ComPtr<IDirect3DSurface9> depth,target,readback;
    auto* device=host.device;
    Hr(device->CreateVertexBuffer(geometry.record->vertexCount*sizeof(mdl::SkinnedVertexBase),0,0,D3DPOOL_MANAGED,&body,nullptr),"create DX9 body buffer");
    Hr(device->CreateVertexBuffer(geometry.record->vertexCount*sizeof(mdl::EdgeVertex),0,0,D3DPOOL_MANAGED,&edge,nullptr),"create DX9 outline buffer");
    // PMD initializes the diffuse field on load and CPU skinning retains it.
    mdl::EdgeVertex* edgeData=nullptr;
    Hr(edge->Lock(0,0,reinterpret_cast<void**>(&edgeData),0),"initialize PMD outline color");
    for(unsigned i=0;i<geometry.record->vertexCount;++i)edgeData[i].diffuse=0xff000000;
    Hr(edge->Unlock(),"publish PMD outline color");
    Hr(device->CreateIndexBuffer(geometry.record->indexCount*sizeof(WORD),0,D3DFMT_INDEX16,D3DPOOL_MANAGED,&indices,nullptr),"create shared topology on DX9");
    WORD* indexData=nullptr;
    Hr(indices->Lock(0,0,reinterpret_cast<void**>(&indexData),0),"upload DX9 topology");
    for(unsigned i=0;i<geometry.record->indexCount;++i)indexData[i]=geometry.indices[i*2];
    Hr(indices->Unlock(),"publish DX9 topology");
    geometry.record->vertexBuffer=body.Get();geometry.record->vertexBuffer2=edge.Get();geometry.record->indexBuffer=indices.Get();
    Hr(device->GetRenderTarget(0,&target),"get DX9 render target");
    D3DSURFACE_DESC targetDesc{};Hr(target->GetDesc(&targetDesc),"read DX9 render dimensions");
    Hr(device->CreateDepthStencilSurface(targetDesc.Width,targetDesc.Height,D3DFMT_D24S8,D3DMULTISAMPLE_NONE,0,TRUE,&depth,nullptr),
        "create DX9 depth on the matched adapter");
    Hr(device->CreateOffscreenPlainSurface(targetDesc.Width,targetDesc.Height,targetDesc.Format,D3DPOOL_SYSTEMMEM,&readback,nullptr),
        "create DX9 readback on the matched adapter");
    const auto place=[&](float occludingDepth,float normalZ,bool disabled) {
        ShutdownD3D12Native();
        model_vertex_cache::Forget(reinterpret_cast<unsigned char*>(geometry.record.get()));
        for(unsigned i:{9u,2u,7u})geometry.vertices[i].position[2]=occludingDepth;
        for(unsigned i:{10u,3u,8u}) {
            auto& v=geometry.vertices[i];
            v.position[2]=.30f;
            v.normal[0]=.8f;v.normal[1]=0;v.normal[2]=normalZ;v.edgeDisabled=disabled;
        }
    };
    unsigned ink=0;
    const auto frame=[&](const wchar_t* name,bool fitted) {
        settings.silhouetteHullEnabled=fitted;
        const auto file=output/name;
        const auto center=Capture(host,file)&0xffffff;
        auto native=pixels(file);
        std::ifstream header(file,std::ios::binary);
        header.seekg(sizeof(BITMAPFILEHEADER));BITMAPINFOHEADER info{};
        header.read(reinterpret_cast<char*>(&info),sizeof info);
        Check(bool(header) && info.biWidth>0 && info.biHeight<0,"read dimensions of matched DX12 capture");
        const UINT width=UINT(info.biWidth),height=UINT(-info.biHeight);
        Check(width<=targetDesc.Width && height<=targetDesc.Height,"DX9 target fits DX12 scene viewport");
        const D3DVIEWPORT9 viewport{0,0,width,height,0,1};
        ComPtr<IDirect3DStateBlock9> saved;
        Hr(device->CreateStateBlock(D3DSBT_ALL,&saved),"preserve DX9 state");
        Hr(device->SetDepthStencilSurface(depth.Get()),"bind DX9 scene depth");
        Hr(device->SetViewport(&viewport),"match DX12 viewport");
        device->SetRenderState(D3DRS_ZENABLE,TRUE);
        device->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
        device->SetRenderState(D3DRS_AMBIENT,0xffffffff);
        device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        Check(UpdateModelVertexBuffersCpu(&app,app.ModelSlot(0),host.World()),"skin the same model through the DX9 CPU path");
        Hr(device->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xffffffff,1,0),"clear DX9 reference");
        Hr(device->BeginScene(),"begin DX9 reference");
        RenderModelsFixed(&app,false);
        Hr(device->EndScene(),"end DX9 reference");
        Hr(device->GetRenderTargetData(target.Get(),readback.Get()),"read DX9 hull pixels");
        D3DLOCKED_RECT lock{};Hr(readback->LockRect(&lock,nullptr,D3DLOCK_READONLY),"sample DX9 hull");
        unsigned differences=0,dx9Ink=0,dx12Ink=0;
        const auto* middle=reinterpret_cast<const DWORD*>(static_cast<const char*>(lock.pBits)+(height/2)*lock.Pitch);
        const DWORD center9=middle[width/2]&0xffffff;
        for(unsigned y=height/4;y<3*height/4;++y) {
            const auto* row=reinterpret_cast<const DWORD*>(static_cast<const char*>(lock.pBits)+y*lock.Pitch);
            for(unsigned x=0;x<width;++x) {
                differences+=((row[x]^native[y*width+x])&0xffffff)!=0;
                dx9Ink+=(row[x]&0xffffff)==0;dx12Ink+=(native[y*width+x]&0xffffff)==0;
            }
        }
        Hr(readback->UnlockRect(),"release DX9 readback");
        Hr(device->SetDepthStencilSurface(nullptr),"release DX9 reference depth");
        Hr(saved->Apply(),"restore DX9 state");
        std::printf("HULL_PARITY frame=%ls compared=%u differing=%u black=%u/%u center=%06lx/%06lx\n",
            name,width*(3*height/4-height/4),differences,dx9Ink,dx12Ink,center9,center);
        Check(center9==center && differences<=2,"DX9 and DX12 agree on depth visibility and shell coverage");
        ink=dx12Ink;
        return std::make_pair(center,std::move(native));
    };

    // The body lies between the two possible positions of the same rear shell.
    // Require a visible outer rim too, so a clipped or missing shell cannot pass.
    place(.36f,.6f,false);
    const auto classic=frame(L"hull-classic.bmp",false);
    Check(classic.first==0 && ink>100,"the original MMD shell is visible in front of the body");
    const auto fitted=frame(L"hull-fit.bmp",true);
    Check(fitted.first==0xffffff && ink>100,"the fitted shell retreats behind the body but keeps its outer rim");
    Check(frame(L"hull-restored.bmp",false)==classic,"clearing the checkbox restores original pixels");
    Check(frame(L"hull-fit-restored.bmp",true)==fitted,"restoring fitted outlines reproduces the same pixels");

    // With the body beyond the fitted shell, both modes can draw at the center.
    place(.94f,.6f,false);
    for(bool fit:{false,true}) {
        geometry.materials[0].doubleSided=1;
        const auto visible=frame(fit?L"hull-fit-exposed.bmp":L"hull-classic-exposed.bmp",fit);
        Check(visible.first==0 && ink>100,"the enabled PMD outline is visible over a distant body");
        geometry.materials[0].doubleSided=0;
        const auto hidden=frame(fit?L"hull-fit-off.bmp":L"hull-classic-off.bmp",fit);
        Check(hidden.first==0xffffff && ink==0,"disabling the material outline removes all shell pixels");
    }
    geometry.materials[0].doubleSided=1;
    place(.94f,.6f,true);
    Check(frame(L"hull-fit-disabled-vertices.bmp",true).first==0xffffff && ink==0,
          "fitted outlines do not turn inset vertices into visible ink");
    ShutdownD3D12Native();
    model_vertex_cache::Forget(reinterpret_cast<unsigned char*>(geometry.record.get()));
    geometry.Set(true,false);
    geometry.record->vertexBuffer=nullptr;geometry.record->vertexBuffer2=nullptr;geometry.record->indexBuffer=nullptr;
    antialias::Release(&app);
}
