// Record a real viewport pass against the real device and read its depth back.
// Only callback registration is intercepted; all render/copy commands use D3D12.
struct DepthProbe {
    inline static DepthProbe* active=nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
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
            const auto desc=frame.depth->GetDesc();
            Check(desc.SampleDesc.Count==1&&desc.Format==DXGI_FORMAT_R32_TYPELESS,"viewport plugins always receive single-sample typeless depth");
            UINT64 bytes;frame.device->GetCopyableFootprints(&desc,0,1,0,&self.footprint,nullptr,nullptr,&bytes);
            D3D12_RESOURCE_DESC buffer{};buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;buffer.Width=bytes;
            buffer.Height=1;buffer.DepthOrArraySize=1;buffer.MipLevels=1;buffer.SampleDesc.Count=1;buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;self.readback.Reset();
            Hr(frame.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&self.readback)),"allocate plugin depth readback");
            Check(frame.retain(frame.lifetime,self.readback.Get())==MMS_OK,"retain plugin depth readback through submission");
            D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition={frame.depth,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_COPY_SOURCE};
            frame.commands->ResourceBarrier(1,&barrier);
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=frame.depth;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=self.readback.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=self.footprint;
            frame.commands->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);frame.commands->ResourceBarrier(1,&barrier);
            self.width=frame.width;self.height=frame.height;++self.calls;return MMS_OK;
        }catch(const std::exception& e){self.error=e.what();return MMS_E_NOT_READY;}
    }
    void Verify() {
        Check(error.empty()&&calls&&readback,"viewport callback recorded successfully");
        void* data;Hr(readback->Map(0,nullptr,&data),"read actual plugin depth");
        const auto* row=reinterpret_cast<const float*>(static_cast<const char*>(data)+footprint.Offset+(height/2)*footprint.Footprint.RowPitch);
        const float center=row[width/2];D3D12_RANGE empty{0,0};readback->Unmap(0,&empty);
        Check(std::abs(center-.2f)<.0001f,"plugin depth resolve preserves nearest model depth");
    }
};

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
    Hr(host.device->CreateTexture(63,31,0,D3DUSAGE_AUTOGENMIPMAP,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr),"create source with hidden automatic mips");
    Check(texture->GetLevelCount()==1,"D3D9 exposes only mip zero for automatic chain");
    D3DLOCKED_RECT rect{};Hr(texture->LockRect(0,&rect,nullptr,0),"fill automatic mip source");
    for(unsigned y=0;y<31;++y)for(unsigned x=0;x<63;++x)
        reinterpret_cast<DWORD*>(static_cast<char*>(rect.pBits)+y*rect.Pitch)[x]=(x+y)%2?0xffffffffu:0xff000000u;
    texture->UnlockRect(0);entry.comObject=texture.Detach();
    const DWORD reduced=Capture(host,output/L"autogen-mip-chain.bmp");
    for(unsigned shift:{0u,8u,16u})Check(std::abs(int((reduced>>shift)&255)-128)<5,"automatic odd-sized checker mips converge to grey without aliasing");
    ShutdownD3D12Native();entry.comObject->Release();free(entry.heapBuffer);entry={};geometry.materials[0].texturePath[0]=0;
}

template<class ReadPixels>
void SilhouetteChecks(Host& host,Geometry& geometry,const fs::path& output,const ReadPixels& pixels) {
    auto& app=*host.app;
    auto& settings=app.antialiasing;
    settings.enabled=false;
    app.EditMode()=ViewportEditMode::None;
    app.state.blackBackgroundEnabled=0;
    geometry.Set(true,false);
    std::swap(geometry.indices[8],geometry.indices[10]); // opposite winding for the shell
    geometry.record->edgeScale=40.f;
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
    Hr(device->CreateIndexBuffer(6*sizeof(WORD),0,D3DFMT_INDEX16,D3DPOOL_MANAGED,&indices,nullptr),"create shared topology on DX9");
    WORD* indexData=nullptr;
    Hr(indices->Lock(0,0,reinterpret_cast<void**>(&indexData),0),"upload DX9 topology");
    for(unsigned i=0;i<6;++i)indexData[i]=geometry.indices[i*2];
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
    const auto frame=[&](const wchar_t* name,antialias::OutlineHull hull,float push) {
        settings.outlineHull=hull;settings.outlinePushBack=push;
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
        Check(differences<=2,"DX9 and DX12 cover the same pixels across the overlapping shells");
        return std::make_pair(center,std::move(native));
    };
    using Hull=antialias::OutlineHull;
    place(.29f,-.6f,false);
    const auto classic=frame(L"hull-front-classic.bmp",Hull::Classic,0);
    const auto front=frame(L"hull-front-silhouette.bmp",Hull::Silhouette,.25f);
    Check(classic.first==0 && front.first==0xffffff,"DX12 front normals retract behind an adjacent body surface");
    Check(frame(L"hull-front-restored.bmp",Hull::Classic,1)==classic,"restoring classic DX12 yields identical pixels");
    place(.30f,-.6f,false);
    Check(frame(L"hull-coplanar-front.bmp",Hull::Silhouette,0).first==0xffffff,
        "a collapsed coplanar shell cannot cover the body at zero push-back");
    place(.29f,-.2f,false);
    const auto grazing=frame(L"hull-grazing-front.bmp",Hull::Silhouette,0);
    Check(grazing.first==0xffffff,"grazing front normals clamp forward protrusion behind an adjacent body surface");
    Check(std::count_if(grazing.second.begin(),grazing.second.end(),[](DWORD p){return (p&0xffffff)==0;})>100,
        "grazing front normals retain visible outer silhouette pixels at zero push-back");
    place(.36f,.6f,false);
    const auto shallow=frame(L"hull-back-shallow.bmp",Hull::Silhouette,.1f);
    const auto deep=frame(L"hull-back-deep.bmp",Hull::Silhouette,.75f);
    Check(shallow.first==0 && deep.first==0xffffff,"DX12 back-facing shell crosses the occluder as push-back increases");
    Check(std::count_if(deep.second.begin(),deep.second.end(),[](DWORD p){return (p&0xffffff)==0;})>100,
        "visible part of the rear-facing DX12 outline stays outside the occluder");
    place(.36f,.6f,true);
    const auto inset=frame(L"hull-inset-classic.bmp",Hull::Classic,0);
    Check(frame(L"hull-inset-silhouette.bmp",Hull::Silhouette,1)==inset,"DX12 preserves the packed disabled inset exactly");
    geometry.record->vertexBuffer=nullptr;geometry.record->vertexBuffer2=nullptr;geometry.record->indexBuffer=nullptr;
    antialias::Release(&app);
}
