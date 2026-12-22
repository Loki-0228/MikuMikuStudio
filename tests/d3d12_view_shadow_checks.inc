#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
void CheckCameraGround(Host& host) {
    auto& app = *host.app;
    const LayerProbe::FixtureEdit<std::uint8_t> enabled(app.GroundShadowEnabled(), 1);
    const LayerProbe::FixtureEdit<std::uint8_t> blend(app.ProjectedShadowBlendEnabled(), 1);
    const LayerProbe::FixtureEdit<std::uint8_t> background(app.state.blackBackgroundEnabled, 0);
    const LayerProbe::FixtureEdit<float> vertical(app.LightDirection()[1], -1.f);
    const LayerProbe::FixtureEdit<float> forward(app.LightDirection()[2], 0.f);
    Geometry geometry(host);
    geometry.Set(true, false);
    geometry.materials[0].diffuse[3] = 1.f;
    geometry.materials[0].doubleSided = 1;
    // Two overlapping floors at different heights cast onto the same pixels.
    // A second blend would darken the projection a second time.
    for (unsigned i = 0; i < 6; ++i) {
        auto& p = geometry.vertices[geometry.indices[i * 2]].position;
        p[1] = i < 3 ? .55f : .65f;
        p[2] = (i % 3 == 1 ? .8f : .2f) - (i < 3 ? 0.f : .1f);
    }
    std::array<D3D12SceneView, 2> cameras{};
    for (unsigned i = 0; i < cameras.size(); ++i) {
        auto& c = cameras[i];
        c.id = i + 1;
        c.width = 96;
        c.height = 64;
        c.samples = i ? 4 : 1;
        std::copy_n(host.World(), 16, c.world);
        std::copy_n(host.World(), 16, c.view);
        std::copy_n(host.World(), 16, c.projection);
        c.projection[9] = .7f;
        c.eye = {0.f, 0.f, -2.f, 30.f, true};
        Check(!c.groundShadow, "auxiliary ground shadow is opt-in");
    }
    D3D12SceneCapture output;
    output.readback = true;
    using Images = std::array<std::vector<std::uint8_t>, 2>;
    const auto draw = [&](bool allowUnsupported = false) {
        const auto consume = [](void*, const D3D12SceneImage&) { return true; };
        const auto prior = output.images;
        if (!RenderD3D12SceneViews(&app, host.World(), cameras.data(), cameras.size(), consume, nullptr, &output)) {
            if (allowUnsupported && std::strstr(D3D12NativeStatus(), "MSAA unsupported")) {
                Check(output.images == prior, "unsupported MSAA preserves the entire previous batch");
                return Images{};
            }
            throw std::runtime_error(D3D12NativeStatus());
        }
        if (!WaitD3D12Native()) throw std::runtime_error(D3D12NativeStatus());
        Images images{};
        Check(output.images.size() == cameras.size(), "both ground views published");
        for (unsigned i = 0; i < cameras.size(); ++i) {
            const auto& c = cameras[i];
            const auto& image = output.images[i];
            Check(image->groundShadow == (c.groundShadow && app.GroundShadowEnabled()) &&
                image->samples == c.samples && image->id == c.id && image->CopyBgra(images[c.id - 1]),
                "capture records effective ground projection and independent sample count");
        }
        return images;
    };
    const auto clear = draw();
    cameras[0].groundShadow = true;
    const auto single = draw();
    Check(single[0] != clear[0] && single[1] == clear[1], "ground projection is isolated to one camera");
    cameras[1].groundShadow = true;
    std::swap(cameras[0], cameras[1]);
    const auto both = draw();
    Check(both[0] == single[0] && both[1] != clear[1], "ground projection follows reordered mixed-MSAA views");
    for (size_t i = 0; i < both.size(); ++i) {
        constexpr size_t center = (19 * 96 + 48) * 4;
        const auto light = clear[i][center], dark = both[i][center];
        std::printf("camera ground id=%zu clear=%u projected=%u\n", i + 1, unsigned(light), unsigned(dark));
        // projectedColor uses the model edge alpha times the stock 166/255 mask.
        Check(light == 255 && dark == 255 - 166, "overlapping ground projections blend exactly once");
    }
    app.GroundShadowEnabled() = 0;
    Check(draw() == clear, "disabling scene ground projection restores both images");
    app.GroundShadowEnabled() = 1;
    Check(draw() == both, "reusing a stencil target clears the previous projection");
    cameras[0].samples = 8;
    const auto eight = draw(true);
    if (!eight[1].empty()) {
        Check(eight[0] == both[0] && eight[1][(19 * 96 + 48) * 4] == 89 && eight[1] != both[1],
              "8x MSAA resolves projected coverage without disturbing the single-sample view");
        std::puts("PASS DX12 camera ground projection 8x MSAA");
    } else std::puts("SKIP DX12 camera ground projection 8x MSAA unsupported");
    cameras[0].samples = 4;
    Check(draw() == both, "returning to 4x restores the previous resolved color");
    std::puts("PASS DX12 camera ground projection, stencil, mixed MSAA and independent opt-in");
}

// Move the entire model only in the POST_SKIN GPU stream. In particular, no
// vertex revision or bone update can invalidate the shadow fit on our behalf.
struct ShadowDeformer {
    inline static ShadowDeformer* active = nullptr;
    std::array<float, 12> x{};
    LayerProbe::Buffer upload;
    unsigned calls = 0;
    const Geometry& geometry;
    bool inspect = false, zplot = false;
    MmsDx12FrameShadowDataV1 duringDeform{}, beforeDraw{}, afterDraw{};
    ID3D12Resource* zplotColor = nullptr;
    bool selectedColor = false;

    explicit ShadowDeformer(const Geometry& model) : geometry(model) {
        Check(MH_Initialize() == MH_OK, "initialize shadow deformer probe");
        active = this;
    }
    ~ShadowDeformer() {
        WaitD3D12Native();
        MH_Uninitialize();
        active = nullptr;
        plugins::ForgetSceneObject(reinterpret_cast<unsigned char*>(geometry.record.get()));
    }
    void Install() {
        const auto hook = [](auto target, decltype(target) callback) {
            auto* address = reinterpret_cast<void*>(target);
            Check(MH_CreateHook(address, reinterpret_cast<void*>(callback), nullptr) == MH_OK &&
                  MH_EnableHook(address) == MH_OK, "install shadow deformer callback");
        };
        hook(&plugins::HasGpuDx12Deformers, &Has);
        hook(&plugins::EvaluateGpuDx12Deformers, &Deform);
        hook(&plugins::HasDx12ViewportPass, &Viewport);
        hook(&plugins::HasDx12FramePrepare, &HasPrepare);
        hook(&plugins::PrepareDx12ViewportFrame, &Observe);
        hook(&plugins::RecordDx12ViewportPreprocess, &Observe);
        hook(&plugins::HasDx12MaterialSelectors, &Selector);
        hook(&plugins::SelectDx12Material, &Select);
    }
    static bool Viewport() noexcept { return active->inspect; }
    static bool HasPrepare(bool video) noexcept { return !video && Viewport(); }
    static bool Selector(uint32_t) noexcept { return active->zplot; }
    static ID3D12PipelineState* Select(const MmsDx12MaterialDrawV1& draw, bool*, uint32_t mode) noexcept {
        if (mode == MMS_DX12_GEOMETRY_ZPLOT) active->zplotColor = draw.script.colors[0].resource;
        return nullptr;
    }
    static MmsResult Observe(const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1&,
                             const plugins::Dx12SceneTargetSink*, const MmsDx12VideoSampleInfoV1*) noexcept {
        auto& data = frame.commands ? active->afterDraw : active->beforeDraw;
        data = {{sizeof(data), 1, 0}};
        if (!frame.queryData || frame.queryData(frame.frameDataContext, MMS_DX12_FRAME_DATA_SHADOW,
                                                &data, sizeof(data)) != MMS_OK) data = {};
        if (frame.commands) {
            active->selectedColor = active->zplotColor && active->zplotColor == data.selfShadowMap;
            active->zplotColor = nullptr;
        }
        return MMS_E_NOT_FOUND;
    }
    static bool Has(uint32_t stage) noexcept { return stage == MMS_DEFORMER_STAGE_POST_SKIN; }
    static int32_t Deform(uint32_t stage, const MmsDx12DeformerFrameV1& frame) noexcept {
        auto& self = *active;
        if (!Has(stage) || frame.vertexCount != self.x.size() || frame.rangeCount != 1 ||
            !frame.vertexBuffer || !frame.commands) return MMS_E_ARGUMENT;
        if (self.inspect) {
            constexpr char key[] = MMS_DX12_FRAME_DATA_SHADOW;
            auto& data = self.duringDeform;
            data = {{sizeof(data), 1, 0}};
            if (!frame.queryData || frame.queryData(frame.dataContext, {key, sizeof(key) - 1},
                                                    &data, sizeof(data)) != MMS_OK) return MMS_E_FAILED;
        }
        if (!self.upload) {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = sizeof(self.x);
            desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(frame.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&self.upload)))) return MMS_E_MEMORY;
        }
        void* data = nullptr;
        const D3D12_RANGE empty{};
        if (FAILED(self.upload->Map(0, &empty, &data))) return MMS_E_FAILED;
        std::memcpy(data, self.x.data(), sizeof(self.x));
        self.upload->Unmap(0, nullptr);
        constexpr auto copy = D3D12_RESOURCE_STATE_COPY_DEST, uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        LayerProbe::Transition(frame.commands, frame.vertexBuffer, uav, copy);
        for (unsigned i = 0; i < self.x.size(); ++i)
            frame.commands->CopyBufferRegion(frame.vertexBuffer, i * frame.vertexStride,
                                              self.upload.Get(), i * sizeof(float), sizeof(float));
        LayerProbe::Transition(frame.commands, frame.vertexBuffer, copy, uav);
        ++self.calls;
        return MMS_OK;
    }
};

void CheckCameraShadows(Host& host) {
    CheckCameraGround(host);
    auto& app = *host.app;
    Check(!app.ModelSlot(0), "camera shadow fixture owns an empty model slot");
    const LayerProbe::FixtureEdit<std::uint8_t> enabled(app.state.selfShadowEnabled, 1);
    const LayerProbe::FixtureEdit<std::int32_t> mode(app.SelfShadowMode(), 1);
    const LayerProbe::FixtureEdit<float> light(app.LightDirection()[2], 1.f);
    const LayerProbe::FixtureEdit<float> distance(app.ShadowDistance(), .1f);
    const LayerProbe::FixtureEdit<unsigned> limit(app.ShadowResolutionLimit(), 1024);
    const LayerProbe::FixtureEdit<bool> adaptive(app.AdaptiveShadowResolution(), true);
    const LayerProbe::FixtureEdit<bool> filter(app.ShadowFilterEnhanced(), false);
    const LayerProbe::FixtureEdit<unsigned> quality(app.DynamicShadowQuality(), 0);
    const LayerProbe::FixtureEdit<D3DMATRIX> projection(app.LightViewProjection(), host.identity);

    // A white lit band and grey shadow band make coverage measurable with
    // the stock shader even on a machine with no installed toon textures.
    Microsoft::WRL::ComPtr<IDirect3DTexture9> ramp;
    Hr(host.device->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &ramp, nullptr),
       "create in-memory shadow ramp");
    D3DLOCKED_RECT lock{};
    Hr(ramp->LockRect(0, &lock, nullptr, 0), "lock shadow ramp");
    for (int y = 0; y < 2; ++y) {
        auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + y * lock.Pitch);
        row[0] = row[1] = y ? 0xff404040u : 0xffffffffu;
    }
    Hr(ramp->UnlockRect(0), "unlock shadow ramp");
    const LayerProbe::FixtureEdit<IDirect3DTexture9*> toon(app.ToonTexture(0), ramp.Get());
    std::array<mdl::ModelMaterialRecord, 2> materials{};
    Geometry geometry(host);
    geometry.Set(true, false);
    geometry.record->toonFlag = 1;
    for (auto& material : materials) {
        material = geometry.materials[0];
        material.faceVertexCount = 3;
        material.doubleSided = 1;
        material.diffuse[3] = 1.f;
    }
    geometry.record->materials = materials.data();
    geometry.record->materialCount = unsigned(materials.size());
    // The camera near plane clips the small caster at z=.2. The +Z light
    // must still cast it onto the larger receiver at z=.8. Place both
    // beyond the primary viewport's adaptive coverage.
    constexpr float offset = 18.f;
    for (unsigned i = 0; i < 6; ++i) {
        auto& p = geometry.vertices[geometry.indices[2 * i]].position;
        const float scale = i < 3 ? .4f : 1.f;
        p[0] = offset + p[0] * scale;
        p[1] *= scale;
    }
    std::array<D3D12SceneView, 2> cameras{};
    for (unsigned i = 0; i < cameras.size(); ++i) {
        auto& camera = cameras[i];
        camera.id = i + 1;
        camera.width = 64;
        camera.height = 48;
        std::copy_n(host.World(), 16, camera.world);
        std::copy_n(host.World(), 16, camera.view);
        std::copy_n(host.World(), 16, camera.projection);
        camera.view[12] = -offset + (i ? .25f : -.25f);
        camera.view[14] = -.4f;
        camera.eye = {0.f, 0.f, -2.f, 30.f, true};
        Check(!camera.selfShadow, "auxiliary self-shadow is opt-in");
    }
    using Rows = std::array<LayerProbe::CameraRow, 2>;
    const auto collect = [](void* user, const D3D12SceneImage& image) {
        auto& rows = *static_cast<Rows*>(user);
        if (!image.id || image.id > rows.size()) return false;
        rows[image.id - 1].Record(image, image.color, image.worldViewProjection);
        return true;
    };
    const auto draw = [&] {
        const SettingsSnapshot settings(app);
        Rows rows{};
        if (!RenderD3D12SceneViews(&app, host.World(), cameras.data(), cameras.size(), collect, &rows) ||
            !WaitD3D12Native()) throw std::runtime_error(D3D12NativeStatus());
        settings.Verify(app);
        Check(rows[0].pixels && rows[1].pixels && rows[0].serial == rows[1].serial &&
              rows[0].generation == rows[1].generation, "shadow cameras share one GPU frame");
        return std::array<std::vector<DWORD>, 2>{rows[0].Read(), rows[1].Read()};
    };
    const auto lit = draw();
    cameras[0].selfShadow = true;
    const auto one = draw();
    Check(one[1] == lit[1], "one camera's shadow leaves the other camera unchanged");
    cameras[1].selfShadow = true;
    std::swap(cameras[0], cameras[1]);
    const auto both = draw();
    Check(one[0] == both[0], "shadow stays with the camera across reordering");
    for (unsigned i = 0; i < cameras.size(); ++i) {
        const unsigned center = i ? 40 : 24;
        const auto bright = lit[i][center] & 255u;
        const auto dark = both[i][center] & 255u;
        const auto side = both[i][center + 9] & 255u;
        std::printf("camera shadow id=%u lit=%lu shaded=%lu side=%lu\n", i + 1, bright, dark, side);
        Check(bright > 220 && dark > 0 && dark + 100 < bright && side > 220,
              "the off-camera caster shades only the center of the visible receiver");
    }
    materials[0].diffuse[3] = .98f; // PMD's explicit no-cast material.
    Check(draw() == lit, "removing the caster restores the lit receiver with shadow sampling active");
    materials[0].diffuse[3] = 1.f;
    app.state.selfShadowEnabled = 0;
    Check(draw() == lit, "the scene shadow switch overrides both camera requests");
    app.state.selfShadowEnabled = 1;
    app.SelfShadowMode() = 0;
    Check(draw() == lit, "shadow mode zero overrides both camera requests");
    app.SelfShadowMode() = 1;
    Check(draw() == both, "restoring the scene switch restores both shadows");
    for (auto& camera : cameras) camera.selfShadow = false;
    Check(draw() == lit, "opting out restores both original scanlines");
    std::puts("PASS DX12 camera self-shadow, off-camera caster, independent opt-in and restoration");

    // Keep both materials nearly opaque, but exercise the separate submission
    // used for cross-material sorting in addition to the unsorted path.
    for (auto& material : materials) material.diffuse[3] = .999f;
    app.AdaptiveShadowResolution() = false; // Fit the scene regardless of the primary camera's frustum.
    const LayerProbe::FixtureEdit<TransparentSortPrecision> precision(
        app.TransparentMaterialSortPrecision(), TransparentSortPrecision::Off);
    ShadowDeformer deformer(geometry);
    deformer.Install();
    for (auto tier : {TransparentSortPrecision::Off, TransparentSortPrecision::Standard}) {
        app.TransparentMaterialSortPrecision() = tier;
        for (float dx : {0.f, 64.f, -64.f, 0.f}) {
            const float x = offset + dx;
            deformer.x.fill(x); // Unreferenced vertices participate in the GPU bounds too.
            for (unsigned i = 0; i < 6; ++i) {
                const auto index = geometry.indices[2 * i];
                deformer.x[index] = geometry.vertices[index].position[0] + dx;
            }
            for (auto& camera : cameras) {
                camera.selfShadow = true;
                camera.view[12] = -x + (camera.id == 2 ? .25f : -.25f);
            }
            const auto calls = deformer.calls;
            const auto rows = draw();
            const auto& fit = app.LightViewProjection();
            const float clipX = x * fit._11 + fit._41;
            std::printf("post-skin shadow sorted=%d dx=%.0f clipX=%.3f centers=%lu,%lu\n",
                tier != TransparentSortPrecision::Off, dx, clipX, rows[0][24] & 255u, rows[1][40] & 255u);
            Check(deformer.calls == calls + 1 && std::abs(clipX) < 1.f,
                  "primary shadow projection covers this frame's post-skin geometry");
            for (unsigned i = 0; i < rows.size(); ++i) {
                const unsigned center = i ? 40 : 24;
                const auto dark = rows[i][center] & 255u, side = rows[i][center + 9] & 255u;
                Check(dark > 0 && dark + 100 < side && side > 220,
                      "auxiliary views shadow the deformed receiver with static bones");
            }
        }
    }
    std::puts("PASS DX12 post-skin shadow bounds with static bones, both cameras and both sort paths");

    // Exercise slot reuse with and without a map. The fitted matrix is
    // available at frame preparation, the sampled texture only after drawing.
    deformer.inspect = true;
    for (unsigned pass = 0; pass < 9; ++pass) {
        const bool on = pass < 3 || pass >= 6;
        app.state.selfShadowEnabled = on;
        deformer.zplot = pass < 6;
        deformer.duringDeform = deformer.beforeDraw = deformer.afterDraw = {};
        draw();
        const auto& early = deformer.duringDeform;
        const auto& prep = deformer.beforeDraw;
        const auto& ready = deformer.afterDraw;
        constexpr auto matrix = MMS_DX12_FRAME_SHADOW_MATRIX;
        constexpr auto map = MMS_DX12_FRAME_SHADOW_SELF_MAP;
        const auto emptyMap = [](const auto& data) {
            return !data.selfShadowMap && !data.shadowWidth && !data.shadowHeight &&
                   data.shadowMapFormat == DXGI_FORMAT_UNKNOWN && !data.shadowMapState;
        };
        std::printf("shadow publication enabled=%u zplot=%u flags=%x/%x/%x selected=%u\n",
            unsigned(on), unsigned(deformer.zplot), early.flags, prep.flags, ready.flags, unsigned(deformer.selectedColor));
        Check(early.h.size && !(early.flags & (matrix | map)) && emptyMap(early),
              "deformer cannot borrow a shadow from an earlier frame slot");
        Check(prep.h.size && (prep.flags & (matrix | map)) == (on ? matrix : 0) && emptyMap(prep),
              "frame preparation exposes only the current fitted matrix");
        Check(ready.h.size && (ready.flags & (matrix | map)) == (on ? matrix | map : 0) &&
              !std::memcmp(ready.shadowViewProjection, prep.shadowViewProjection, sizeof(ready.shadowViewProjection)),
              "only completed self-shadow passes publish their map");
        if (on) {
            Check(ready.selfShadowMap && ready.shadowWidth > 1 && ready.shadowHeight == ready.shadowWidth &&
                  ready.shadowMapState == (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) &&
                  ready.shadowMapFormat == (deformer.zplot ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_TYPELESS) &&
                  deformer.selectedColor == deformer.zplot, "published shadow matches the actual comparison texture");
        } else Check(emptyMap(ready), "disabled shadows do not expose the white fallback");
    }
    std::puts("PASS DX12 shadow publication after ZPlot, disabled and stock depth across reused slots");
}
#endif
