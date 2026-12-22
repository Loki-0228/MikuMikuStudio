    // The serial graphics queue can reuse one texture per layer. Descriptors,
    // quad vertices and CPU writes to upload memory belong to the waited slot.
    Texture backgroundPicture;
    ComPtr<ID3D12Resource> backgroundVideo;
    uint64_t backgroundVideoRevision = 0;
    bool backgroundDecoded = false;
    std::array<std::array<float, 4>, BackgroundLayers> backgroundRects{};
    std::map<std::tuple<DXGI_FORMAT, UINT, UINT>, ComPtr<ID3D12PipelineState>> backgroundPipelines;

    bool BackgroundVisible() const { return backgroundPicture.gpu || backgroundVideo; }

    bool UploadBackgroundVideo(MMDApp& app, Frame& frame, HudFrame& hud) {
        // Media Foundation owns a bottom-up RGB32 DIB. Read the displayed
        // sample directly, without seeking or reading back the DX9 render target.
        const auto decoded = media::DisplayedVideoFrame(&app);
        auto* surface = app.AviBackgroundSurface();
        const auto revision = decoded ? decoded.Revision() : AviSurfaceRevision(surface);
        if (backgroundVideo && revision && revision == backgroundVideoRevision &&
            bool(decoded) == backgroundDecoded) return false;
        D3DSURFACE_DESC source{};
        if (decoded) {
            source.Width = decoded.Width();
            source.Height = decoded.Height();
        } else {
            // VFW's DrawDib conversion has already written a top-down XRGB
            // offscreen plain surface. The stretched display texture is not lockable.
            Check12(surface->GetDesc(&source), "native AVI frame description");
        }
        if (!backgroundVideo || backgroundVideo->GetDesc().Width != source.Width ||
            backgroundVideo->GetDesc().Height != source.Height) {
            if (backgroundVideo) frame.uploads.push_back(std::move(backgroundVideo));
            AaTexture(backgroundVideo, DXGI_FORMAT_B8G8R8A8_UNORM, source.Width, source.Height);
        }
        const auto desc = backgroundVideo->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
        UINT64 bytes = 0;
        Device()->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &bytes);
        auto& upload = hud.videoUpload;
        Buffer(upload, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped = nullptr;
        D3D12_RANGE noRead{};
        Check12(upload->Map(0, &noRead, &mapped), "native background video map");
        D3DLOCKED_RECT locked{};
        if (!decoded) {
            const auto hr = surface->LockRect(&locked, nullptr, D3DLOCK_READONLY);
            if (FAILED(hr)) {
                upload->Unmap(0, &noRead);
                Check12(hr, "native AVI frame read");
            }
        }
        const size_t rowBytes = size_t(source.Width) * 4;
        auto* target = static_cast<unsigned char*>(mapped) + layout.Offset;
        for (UINT y = 0; y < source.Height; ++y) {
            const auto* row = decoded ? decoded.Pixels() + (source.Height - 1 - y) * rowBytes :
                static_cast<const unsigned char*>(locked.pBits) + size_t(y) * locked.Pitch;
            std::memcpy(target + size_t(y) * layout.Footprint.RowPitch, row, rowBytes);
        }
        if (!decoded) surface->UnlockRect();
        upload->Unmap(0, nullptr);
        CopyOverlayTexture(frame, backgroundVideo.Get(), upload.Get(), layout);
        backgroundVideoRevision = revision;
        backgroundDecoded = bool(decoded);
        return true;
    }

    void PrepareBackground(MMDApp& app, Frame& frame, unsigned slot, std::vector<HudVertex>& vertices) {
        auto& hud = hudFrames[slot];
        auto* picture = app.PictureBackgroundEnabled() ? app.PictureBackgroundTexture() : nullptr;
        const bool video = app.AviBackgroundEnabled() == 1 && app.AviBackgroundSurface();
        if (!video) hud.videoUpload.Reset();
        if (!picture && !video && !BackgroundVisible()) return;

        // A replacement can arrive while the preceding frame still samples
        // the old GPU object. Retire it at this frame's fence, without WaitAll.
        bool changed = picture != backgroundPicture.source.Get();
        if (changed) {
            if (backgroundPicture.gpu) frame.uploads.push_back(std::move(backgroundPicture.gpu));
            backgroundPicture = picture ? UploadSceneTexture(picture, frame) : Texture{};
        }
        if (video) {
            if (UploadBackgroundVideo(app, frame, hud)) changed = true;
        } else if (backgroundVideo) {
            frame.uploads.push_back(std::move(backgroundVideo));
            backgroundVideoRevision = 0;
            changed = true;
        }

        // Use the classic placement with the current viewport, without
        // locking or reading back its write-only DX9 vertex buffers.
        const auto layer = [&](unsigned i, ID3D12Resource* texture) {
            HudDescriptor(texture, BackgroundStart + slot * BackgroundLayers + i, i == 1);
            const auto quad = MakeBackgroundQuad(app, i == 1);
            hud.backgroundFirst[i] = unsigned(vertices.size());
            vertices.insert(vertices.end(), quad.begin(), quad.end());
            const std::array<float, 4> rect{quad[2].x, quad[0].y, quad[0].x, quad[1].y};
            if (rect != backgroundRects[i]) {
                changed = true;
                backgroundRects[i] = rect;
            }
        };
        if (picture) layer(0, backgroundPicture.gpu.Get());
        if (video) layer(1, backgroundVideo.Get());
        if (changed) {
            aaSamples = 0;
            viewportScene.valid = false;
        }
    }

    ID3D12PipelineState* BackgroundPipeline(DXGI_FORMAT format, DXGI_SAMPLE_DESC samples) {
        if (format == DXGI_FORMAT_B8G8R8A8_UNORM && !samples.Quality) {
            for (unsigned i = 0; i < hudPso.size(); ++i)
                if (samples.Count == (1u << i) && hudPso[i][0]) return hudPso[i][0].Get();
        }
        auto& pipeline = backgroundPipelines[{format, samples.Count, samples.Quality}];
        if (!pipeline) {
            auto p = HudPipeline();
            p.RTVFormats[0] = format;
            p.SampleDesc = samples;
            Check12(Device()->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pipeline)), "native background PSO");
        }
        return pipeline.Get();
    }

    std::map<std::tuple<DXGI_FORMAT, UINT, UINT>, ComPtr<ID3D12PipelineState>> sceneBackgroundPipelines;

    // A producer may supply an opaque, display-ready backdrop. Draw before geometry so
    // transparent surfaces, MSAA edges and scene effects all see the correct color.
    bool DrawSceneBackground(ID3D12GraphicsCommandList* commands, unsigned slot,
                             D3D12_CPU_DESCRIPTOR_HANDLE target, DXGI_FORMAT format, DXGI_SAMPLE_DESC samples) {
        MmsDx12FrameLayerV1 layer{};
        if (plugins::QueryDx12FrameLayer("scene.background", layer) != MMS_OK || !layer.color ||
            layer.blendMode != MMS_DX12_LAYER_BLEND_NONE || !(layer.colorState & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE))
            return false;
        const auto desc = layer.color->GetDesc();
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1 ||
            desc.SampleDesc.Count != 1 || (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
            (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM))
            return false;
        EnsureAaBindings();
        auto& pso = sceneBackgroundPipelines[{format, samples.Count, samples.Quality}];
        QuadPipeline(pso, aaRoot.Get(), aaQuad, "copy", false, format, samples);
        // Slots 0..7 are used by AA and scene presentation later in this same list.
        const auto descriptor = (slot * 64 + 8 * 6) * srvStep;
        auto cpu = aaSrvs->GetCPUDescriptorHandleForHeapStart();
        auto gpu = aaSrvs->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += descriptor;
        gpu.ptr += descriptor;
        Device()->CreateShaderResourceView(layer.color, nullptr, cpu);
        ID3D12DescriptorHeap* heap = aaSrvs.Get();
        commands->SetDescriptorHeaps(1, &heap);
        commands->SetGraphicsRootSignature(aaRoot.Get());
        commands->SetGraphicsRootDescriptorTable(0, gpu);
        commands->SetPipelineState(pso.Get());
        commands->OMSetRenderTargets(1, &target, FALSE, nullptr);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, 1, 0, 0);
        return true;
    }

    void DrawBackground(ID3D12GraphicsCommandList* commands, unsigned slot,
                        D3D12_CPU_DESCRIPTOR_HANDLE target, DXGI_FORMAT format, DXGI_SAMPLE_DESC samples) {
        const auto& hud = hudFrames[slot];
        commands->OMSetRenderTargets(1, &target, FALSE, nullptr);
        ID3D12DescriptorHeap* heaps[]{srvs.Get()};
        commands->SetDescriptorHeaps(1, heaps);
        commands->SetPipelineState(BackgroundPipeline(format, samples));
        commands->SetGraphicsRootSignature(hudRoot.Get());
        commands->SetGraphicsRootShaderResourceView(0, hud.vertices->GetGPUVirtualAddress());
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        // Map display pixels into the active scene viewport, including scaled
        // previews and effect targets whose resolution differs from the editor.
        float screen[8]{float(windowScene.left), float(windowScene.top),
            2.f / (windowScene.right - windowScene.left), -2.f / (windowScene.bottom - windowScene.top), 1};
        for (unsigned i = 0; i < BackgroundLayers; ++i) {
            if (!(i == 0 ? backgroundPicture.gpu : backgroundVideo)) continue;
            screen[5] = float(hud.backgroundFirst[i]);
            commands->SetGraphicsRoot32BitConstants(1, 8, screen, 0);
            auto srv = srvs->GetGPUDescriptorHandleForHeapStart();
            srv.ptr += size_t(BackgroundStart + slot * BackgroundLayers + i) * srvStep;
            commands->SetGraphicsRootDescriptorTable(2, srv);
            commands->DrawInstanced(6, 1, 0, 0);
        }
    }
