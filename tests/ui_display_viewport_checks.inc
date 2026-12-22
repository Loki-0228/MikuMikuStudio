// Exercise the actual editor scene, including model dispatch and composition,
// before Present. No screen capture, readback hook or persistent backend switch.
class DisplayViewportCheck {
    using Surface=Microsoft::WRL::ComPtr<IDirect3DSurface9>;
    using Pixels=std::vector<DWORD>;
    MMDApp& app;
    RECT area{};
    unsigned next=0;
    Pixels baseline,preview;
    std::vector<size_t> changed;
    size_t initialCount=0;

    struct StaticFrame {
        MMDApp& app;
        const uint32_t seen=app.MessageSeen();
        const float delta=app.DeltaTime();
        const bool aa=app.antialiasing.enabled;
        explicit StaticFrame(MMDApp& a):app(a) {
            app.MessageSeen()=1;
            app.DeltaTime()=0;
            app.antialiasing.enabled=false;
        }
        ~StaticFrame(){
            app.antialiasing.enabled=aa;
            app.DeltaTime()=delta;
            app.MessageSeen()=seen;
        }
    };
    Pixels Draw(){
        Require(!app.RecordingWindow()&&!app.PlaybackActive()&&FrameSceneRenderable(&app),
                "a live editor scene is available on the isolated desktop");
        updates::FrameScope tick;
        Require(bool(tick)&&updates::Running(),"enter one interactive frame outside the input callback");
        StaticFrame freeze(app);
        plugins::Dx9ViewportFrameScope dx9(app.Renderer()->device);
        const auto before=CompletedEditorScenes();
        RenderFrameScene(&app);
        Require(CompletedEditorScenes()==before+1,"the complete DX9 editor scene reached the back buffer");
        const auto rect=app.ViewportRect();
        if(!next)area=rect;
        Require(!IsRectEmpty(&rect)&&EqualRect(&area,&rect),"compare identical viewport geometry");

        // Resolve the entire back buffer before cropping. A multisampled
        // source cannot be cropped or resized during a D3D9 resolve.
        auto* device=app.Renderer()->device;
        Surface back,resolved,cpu;
        D3DSURFACE_DESC desc{};
        Require(SUCCEEDED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&back))&&
                SUCCEEDED(back->GetDesc(&desc))&&rect.left>=0&&rect.top>=0&&
                unsigned(rect.right)<=desc.Width&&unsigned(rect.bottom)<=desc.Height&&
                (desc.Format==D3DFMT_X8R8G8B8||desc.Format==D3DFMT_A8R8G8B8),
                "the editor rectangle lies inside a 32-bit DX9 back buffer");
        Require(SUCCEEDED(device->CreateRenderTarget(desc.Width,desc.Height,desc.Format,
                    D3DMULTISAMPLE_NONE,0,FALSE,&resolved,nullptr))&&
                SUCCEEDED(device->StretchRect(back.Get(),nullptr,resolved.Get(),nullptr,D3DTEXF_NONE))&&
                SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width,desc.Height,desc.Format,
                    D3DPOOL_SYSTEMMEM,&cpu,nullptr))&&
                SUCCEEDED(device->GetRenderTargetData(resolved.Get(),cpu.Get())),
                "resolve and read actual DX9 editor pixels");
        const size_t width=size_t(rect.right-rect.left),height=size_t(rect.bottom-rect.top);
        Pixels pixels(width*height);
        D3DLOCKED_RECT locked{};
        Require(SUCCEEDED(cpu->LockRect(&locked,&rect,D3DLOCK_READONLY)),"lock the editor viewport");
        for(size_t y=0;y<height;++y){
            const auto* row=static_cast<const unsigned char*>(locked.pBits)+y*locked.Pitch;
            std::memcpy(pixels.data()+y*width,row,width*sizeof(DWORD));
        }
        cpu->UnlockRect();
        return pixels;
    }
    static unsigned Distance(DWORD a,DWORD b){
        unsigned result=0;
        for(unsigned shift:{0u,8u,16u})
            result=std::max(result,unsigned(std::abs(int((a>>shift)&255)-int((b>>shift)&255))));
        return result;
    }
public:
    explicit DisplayViewportCheck(MMDApp& value):app(value){}
    void Capture(unsigned phase){
        Require(phase==next&&phase<=4,"sample baseline, MOVE, Escape, commit and undo in order");
        Require(bool(display_preview::source)==(phase==1),"only the MOVE sample owns a live draft");
        // Warm the renderer before baseline and give the editor a settled
        // static sample after each change without ticking playback or physics.
        Draw();
        auto pixels=Draw();
        ++next;
        const size_t width=area.right-area.left,height=area.bottom-area.top;
        if(phase==0){
            baseline=std::move(pixels);
            return;
        }
        if(phase==1){
            preview=std::move(pixels);
            const DWORD background=app.state.blackBackgroundEnabled?0:0xffffff;
            // Ignore edge HUD, AA noise and alpha. An opaque visible surface
            // must actually uncover the scene background when hidden.
            for(size_t y=height/10;y<height-height/10;++y)
                for(size_t x=width/10;x<width-width/10;++x){
                    const auto i=y*width+x;
                    if(Distance(baseline[i],preview[i])>=24&&Distance(preview[i],background)<=2)
                        changed.push_back(i);
                }
            initialCount=changed.size();
        }else{
            const auto& expected=phase==3?preview:baseline;
            changed.erase(std::remove_if(changed.begin(),changed.end(),[&](size_t i){
                return Distance(pixels[i],expected[i])>2;
            }),changed.end());
        }
        std::printf("Display DX9 phase=%u viewport=%zux%zu matched=%zu/%zu\n",
                    phase,width,height,changed.size(),initialCount);
        Require(changed.size()>=16&&changed.size()*10>=initialCount*9,
                "the same interior surface pixels follow visibility across the entire gesture and history");
        if(phase==4){
            const auto i=changed.front();
            std::printf("Timeline DLL display viewport PASS: DX9, %zu pixels, (%zu,%zu) %06lx -> %06lx -> %06lx\n",
                        changed.size(),i%width,i/width,baseline[i]&0xffffff,preview[i]&0xffffff,pixels[i]&0xffffff);
        }
    }
};
