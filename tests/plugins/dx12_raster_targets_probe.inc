// Exercises both attachment entry points on the same ordinary viewport.
struct RasterAttachments {
    MmsDx12SceneTargetsV1 targets{};
    ComPtr<ID3D12Resource> resources[3];
    ComPtr<ID3D12DescriptorHeap> heaps[3];

    bool Create(ID3D12Device& device, UINT samples, UINT quality) {
        targets.h = Header<MmsDx12SceneTargetsV1>();
        targets.colorCount = 3; // Pixel outputs 0 and 2, with an unbound middle slot.
        for (unsigned i = 0; i < 3; ++i) {
            const bool depth = i == 2;
            auto& surface = depth ? targets.depth : targets.colors[i * 2];
            D3D12_DESCRIPTOR_HEAP_DESC views{};
            views.Type = depth ? D3D12_DESCRIPTOR_HEAP_TYPE_DSV : D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            views.NumDescriptors = 1;
            if (FAILED(device.CreateDescriptorHeap(&views, IID_PPV_ARGS(&heaps[i])))) return false;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap.CreationNodeMask = heap.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC tex{};
            tex.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            tex.Format = depth ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
            tex.Width = tex.Height = 96;
            tex.DepthOrArraySize = tex.MipLevels = 1;
            tex.SampleDesc = {samples, quality};
            tex.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            constexpr auto sampled = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            if (FAILED(device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &tex,
                    depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : sampled, nullptr, IID_PPV_ARGS(&resources[i])))) return false;
            auto view = heaps[i]->GetCPUDescriptorHandleForHeapStart();
            if (depth) device.CreateDepthStencilView(resources[i].Get(), nullptr, view);
            else device.CreateRenderTargetView(resources[i].Get(), nullptr, view);
            surface = {resources[i].Get(), heaps[i].Get(), view, tex.Format, UINT(tex.Width), tex.Height, tex.SampleDesc};
        }
        return true;
    }

    void TransitionColors(ID3D12GraphicsCommandList& list, bool toTarget) {
        constexpr auto sampled = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        D3D12_RESOURCE_BARRIER changes[2]{};
        for (unsigned i = 0; i < 2; ++i) {
            auto& t = changes[i].Transition;
            t.pResource = resources[i].Get();
            t.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            t.StateBefore = toTarget ? sampled : D3D12_RESOURCE_STATE_RENDER_TARGET;
            t.StateAfter = toTarget ? D3D12_RESOURCE_STATE_RENDER_TARGET : sampled;
        }
        list.ResourceBarrier(2, changes);
    }
};

struct RasterTargetProbe {
    const MmsHostV1* host = nullptr;
    MmsDx12ViewportApiV1 api{};
    std::vector<RasterAttachments> sets;
    const MmsDx12SceneTargetsV1* accepted = nullptr;
    bool expectMsaa = false, fallback = false, failed = false, complete = false;
    uint64_t generation = 0;
    unsigned step = 0, mainDraws = 0, offscreenDraws = 0;
    UINT qualityLevels = 0;
    MmsResult Error(const char* text) {
        if (!failed) host->log(host->context, 3, Text(text));
        failed = true;
        return MMS_E_FAILED;
    }
    static UINT Levels(ID3D12Device& device, DXGI_FORMAT format) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{format, 4};
        return SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) ?
            levels.NumQualityLevels : 0;
    }
    static bool Matches(const MmsDx12SceneTargetsV1& expected, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,
                        const MmsDx12GeometryScriptV1& script) {
        const auto& color = expected.colors[0];
        return desc && desc->NumRenderTargets == 3 && desc->RTVFormats[0] == color.format &&
            desc->RTVFormats[1] == DXGI_FORMAT_UNKNOWN && desc->RTVFormats[2] == expected.colors[2].format &&
            desc->DSVFormat == expected.depth.format && desc->SampleDesc.Count == color.samples.Count &&
            desc->SampleDesc.Quality == color.samples.Quality && script.colors[0].resource == color.resource &&
            !script.colors[1].resource && !script.colors[1].view.ptr &&
            script.colors[2].resource == expected.colors[2].resource && script.depth.resource == expected.depth.resource;
    }
    static MmsResult MMS_CALL Main(void* user, const MmsDx12MaterialDrawV1* draw, ID3D12PipelineState** pso) {
        auto& p = *static_cast<RasterTargetProbe*>(user);
        if (!p.accepted || p.failed || p.mainDraws || (draw->program.mode != MMS_DX12_GEOMETRY_OBJECT &&
            draw->program.mode != MMS_DX12_GEOMETRY_OBJECT_SS)) return MMS_E_NOT_FOUND;
        if (!Matches(*p.accepted, draw->pipeline, draw->script) || !draw->script.scene ||
            bool(draw->script.scene->rasterFlags & MMS_DX12_RASTER_MULTISAMPLE_TARGETS) != p.expectMsaa ||
            FAILED(draw->device->CreateGraphicsPipelineState(draw->pipeline, IID_PPV_ARGS(pso))))
            return p.Error("raster probe: main geometry PSO or attachment state mismatch");
        ++p.mainDraws;
        return MMS_OK;
    }
    struct Replay {
        RasterTargetProbe& probe;
        const MmsDx12SceneTargetsV1& targets;
        ID3D12Device& device;
        unsigned calls = 0;
    };
    static MmsResult MMS_CALL Offscreen(void* user, const MmsDx12OffscreenDrawV1* draw, ID3D12PipelineState** pso) {
        auto& r = *static_cast<Replay*>(user);
        if (r.calls++) return MMS_E_NOT_FOUND;
        if (!(draw->flags & MMS_DX12_OFFSCREEN_SCENE_TARGETS) || !Matches(r.targets, draw->pipeline, draw->script) ||
            FAILED(r.device.CreateGraphicsPipelineState(draw->pipeline, IID_PPV_ARGS(pso))))
            return r.probe.Error("raster probe: offscreen geometry PSO or attachment state mismatch");
        ++r.probe.offscreenDraws;
        return MMS_OK;
    }
    bool ReplayExpect(const MmsDx12ViewportFrameV1& frame, const MmsDx12SceneTargetsV1& t, MmsResult expected) {
        Replay replay{*this, t, *frame.device};
        MmsDx12OffscreenPassV1 pass{};
        pass.h = Header<MmsDx12OffscreenPassV1>(); pass.flags = MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS;
        pass.targets = t; pass.width = t.colors[0].width; pass.height = t.colors[0].height;
        pass.colorFormat = t.colors[0].format; pass.depthFormat = t.depth.format;
        pass.color = t.colors[0].view; pass.depth = t.depth.view; pass.clearDepth = 1;
        pass.select = Offscreen; pass.user = &replay;
        const auto result = frame.recordOffscreen(frame.offscreen, &pass);
        return result == expected && (expected == MMS_OK ? replay.calls != 0 : replay.calls == 0);
    }
    MmsResult Run(const MmsDx12ViewportFrameV1& frame) {
        if (failed || complete || !frame.indexCount || !frame.materialCount) return MMS_OK;
        if (bool(frame.rasterFlags & MMS_DX12_RASTER_MULTISAMPLE_TARGETS) != expectMsaa ||
            (!expectMsaa && frame.rasterFlags != 0)) return Error("raster probe: unexpected frame capability");
        if (generation != frame.deviceGeneration) {
            generation = frame.deviceGeneration;
            sets.clear();
            accepted = nullptr;
            step = fallback ? 1 : 0;
        }
        if (sets.empty()) {
            qualityLevels = std::min(Levels(*frame.device, DXGI_FORMAT_R8G8B8A8_UNORM), Levels(*frame.device, DXGI_FORMAT_D32_FLOAT));
            if (!qualityLevels) return Error("raster probe: test adapter lacks 4x color/depth support");
            sets.resize(qualityLevels > 1 ? 3 : 2);
            for (unsigned i = 0; i < sets.size(); ++i)
                if (!sets[i].Create(*frame.device, i ? 4 : 1, i > 1 ? 1 : 0)) return Error("raster probe: attachment allocation failed");
        }
        mainDraws = offscreenDraws = 0;
        auto& current = sets[fallback ? 1 : step];
        const auto& t = current.targets;
        const auto set = [&](const MmsDx12SceneTargetsV1& next) { return api.setSceneTargets(api.context, &frame, &next); };
        if (set(t) != MMS_OK) return Error("raster probe: valid main targets rejected");
        accepted = &t;
        if (fallback) {
            constexpr float marker[]{.25f, .75f, .125f, 1.f};
            current.TransitionColors(*frame.commands, true);
            frame.commands->ClearRenderTargetView(t.colors[0].view, marker, 0, nullptr);
            current.TransitionColors(*frame.commands, false);
            return MMS_OK;
        }
        const auto& other = sets[step ? 0 : 1].targets;
        const auto reject = [&](const MmsDx12SceneTargetsV1& invalid) {
            return set(invalid) == MMS_E_ARGUMENT && ReplayExpect(frame, invalid, MMS_E_ARGUMENT);
        };
        auto invalid = t; invalid.colors[2] = other.colors[2];
        if (!reject(invalid)) return Error("raster probe: mixed MRT sample counts accepted");
        invalid = t; invalid.depth = other.depth;
        if (!reject(invalid)) return Error("raster probe: mixed depth sample counts accepted");
        invalid = t; ++invalid.colors[2].samples.Quality;
        if (!reject(invalid)) return Error("raster probe: inaccurate MRT sample quality accepted");
        invalid = t; ++invalid.depth.samples.Quality;
        if (!reject(invalid)) return Error("raster probe: inaccurate depth sample quality accepted");
        if (sets.size() > 2 && step) {
            invalid = t; invalid.colors[2] = sets[step == 1 ? 2 : 1].targets.colors[2];
            if (!reject(invalid)) return Error("raster probe: mixed native MRT sample qualities accepted");
            invalid = t; invalid.depth = sets[step == 1 ? 2 : 1].targets.depth;
            if (!reject(invalid)) return Error("raster probe: mixed native depth sample qualities accepted");
        }
        if (!expectMsaa && !reject(sets[1].targets)) return Error("raster probe: legacy host accepted MSAA attachments");
        current.TransitionColors(*frame.commands, true);
        const bool recorded = ReplayExpect(frame, t, MMS_OK);
        current.TransitionColors(*frame.commands, false);
        return recorded && offscreenDraws == 1 ? MMS_OK : Error("raster probe: valid sparse MRT replay after rejection failed");
    }
    static MmsResult MMS_CALL Pre(void* user, const MmsDx12ViewportFrameV1* frame) {
        return static_cast<RasterTargetProbe*>(user)->Run(*frame);
    }
    static void MMS_CALL Retire(void* user, uint64_t generation) {
        auto& p = *static_cast<RasterTargetProbe*>(user);
        if (generation == p.generation) {
            p.accepted = nullptr;
            p.sets.clear();
            p.generation = 0;
        }
    }
    static MmsResult MMS_CALL Post(void* user, const MmsDx12ViewportFrameV1* frame) {
        auto& p = *static_cast<RasterTargetProbe*>(user);
        if (!p.accepted || p.failed) return MMS_OK;
        const auto& expected = *p.accepted;
        MmsDx12SceneTargetsV1 output{};
        if (p.api.readSceneOutputs(p.api.context, frame, &output) != MMS_OK || output.colorCount != expected.colorCount ||
            output.colors[0].resource != expected.colors[0].resource || output.colors[2].resource != expected.colors[2].resource ||
            output.colors[1].resource || output.colors[1].view.ptr || output.depth.resource != expected.depth.resource ||
            bool(frame->rasterFlags & MMS_DX12_RASTER_MULTISAMPLE_TARGETS) != p.expectMsaa ||
            !p.mainDraws) return p.Error("raster probe: rejected submission changed main output or suppressed geometry");
        if (p.fallback) {
            p.accepted = nullptr;
            if (p.step == 1) {
                p.host->log(p.host->context, 1, Text("raster probe declined post after 4x primary marker"));
                p.step = 2;
            }
            return MMS_E_NOT_FOUND;
        }
        char message[180]{};
        std::snprintf(message, sizeof(message), "raster probe PASS samples=%u quality=%u adapterLevels=%u flags=%u mainPSO=%u offscreenPSO=%u",
            expected.colors[0].samples.Count, expected.colors[0].samples.Quality, p.qualityLevels, frame->rasterFlags, p.mainDraws, p.offscreenDraws);
        p.host->log(p.host->context, 1, Text(message));
        p.accepted = nullptr;
        if (++p.step == (p.expectMsaa ? p.sets.size() : 1)) {
            p.complete = true;
            p.host->log(p.host->context, 1, Text("raster probe complete"));
        } else if (frame->requestNextFrame) *frame->requestNextFrame = 1;
        return MMS_OK;
    }
    MmsResult Start(const MmsHostV1& h, MmsDx12MaterialApiV1& material, const wchar_t* mode) {
        host = &h;
        fallback = wcscmp(mode, L"fallback") == 0;
        expectMsaa = fallback || wcscmp(mode, L"msaa") == 0;
        if (h.queryService(h.context, Text(MMS_DX12_VIEWPORT_SERVICE), 1, 0, sizeof(api), &api) != MMS_OK ||
            api.setCallbacks(api.context, Post, Retire, this) != MMS_OK ||
            api.setPreprocess(api.context, Pre, this) != MMS_OK) return MMS_E_FAILED;
        return material.setSelector(material.context, Main, this);
    }
};
