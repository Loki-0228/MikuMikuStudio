    struct ShadowModelBounds {
        struct Buffers {
            ComPtr<ID3D12Resource> gpu, reset, readback;
            size_t capacity = 0;
        };
        struct AsyncSlot : Buffers {
            ComPtr<ID3D12CommandAllocator> allocator;
            dx12_detail::ShadowBoundsRecordings<VertexRange, ComPtr<ID3D12GraphicsCommandList>,
                gpu::Skinning::slotCount> recordings;
        };
        using History = dx12_detail::ShadowBoundsHistory<VertexRange, gpu::Bone, NativeShadowBounds>;
        std::array<AsyncSlot, History::slotCount> slots;
        Buffers postSkin;
        History history;
    } modelBounds;

    using ShadowBoundsKeys = std::array<uint32_t, 8>;
    static void DecodeShadowBounds(ID3D12Resource* readback, size_t count, std::vector<NativeShadowBounds>& out) {
        out.assign(count, NativeShadowBounds{});
        const size_t bytes = count * sizeof(ShadowBoundsKeys);
        void* mapped = nullptr;
        D3D12_RANGE read{0, bytes};
        Check12(readback->Map(0, &read, &mapped), "read skinned shadow bounds");
        const auto* keys = static_cast<const ShadowBoundsKeys*>(mapped);
        for (size_t i = 0; i < count; ++i) {
            if (keys[i][0] > keys[i][3]) continue;
            for (unsigned axis = 0; axis < 6; ++axis) {
                const auto key = keys[i][axis];
                const uint32_t bits = key & 0x80000000u ? key ^ 0x80000000u : ~key;
                auto& point = axis < 3 ? out[i].minimum : out[i].maximum;
                std::memcpy(&point[axis % 3], &bits, sizeof(bits));
            }
        }
        D3D12_RANGE noWrite{};
        readback->Unmap(0, &noWrite);
    }

    void RecordShadowBounds(ID3D12GraphicsCommandList* list, ShadowModelBounds::Buffers& slot, const gpu::Ticket& ticket) {
        using Keys = ShadowBoundsKeys;
        const size_t bytes = shadowModelRanges.size() * sizeof(Keys);
        list->CopyBufferRegion(slot.gpu.Get(), 0, slot.reset.Get(), 0, bytes);
        auto barrier = Barrier(slot.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &barrier);
        list->SetPipelineState(shadowBoundsPso.Get());
        list->SetComputeRootSignature(shadowBoundsRoot.Get());
        const auto vertices = skin.OutputResource(ticket)->GetGPUVirtualAddress();
        ShadowConstants constants{};
        for (unsigned i = 0; i < 16; i += 5) constants.projection[i] = 1.f;
        for (size_t i = 0; i < shadowModelRanges.size(); ++i) {
            const auto& range = shadowModelRanges[i];
            list->SetComputeRootUnorderedAccessView(1, slot.gpu->GetGPUVirtualAddress() + i * sizeof(Keys));
            for (uint32_t offset = 0; offset < range.count; offset += constants.count) {
                constants.count = std::min(range.count - offset, 128u * D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION);
                list->SetComputeRoot32BitConstants(2, 20, &constants, 0);
                list->SetComputeRootShaderResourceView(0, vertices + uint64_t(range.first + offset) * sizeof(gpu::Output));
                list->Dispatch((constants.count + 127) / 128, 1, 1);
            }
        }
        barrier = Barrier(slot.gpu.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &barrier);
        list->CopyBufferRegion(slot.readback.Get(), 0, slot.gpu.Get(), 0, bytes);
        barrier = Barrier(slot.gpu.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(1, &barrier);
    }

    bool PrepareShadowBoundsBuffers(ShadowModelBounds::Buffers& slot) {
        // The first six ordered float keys are XYZ min/max. Two unused words
        // keep every root UAV address 32-byte aligned.
        using Keys = ShadowBoundsKeys;
        const size_t bytes = shadowModelRanges.size() * sizeof(Keys);
        if (shadowModelRanges.size() > slot.capacity) {
            std::vector<Keys> reset(shadowModelRanges.size(), Keys{~0u,~0u,~0u,0,0,0,0,0});
            ComPtr<ID3D12Resource> initial, gpuBounds, readback;
            Upload(initial, reset.data(), bytes);
            Buffer(gpuBounds, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            Buffer(readback, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            slot.reset = std::move(initial);
            slot.gpu = std::move(gpuBounds);
            slot.readback = std::move(readback);
            slot.capacity = shadowModelRanges.size();
            return true;
        }
        return false;
    }

    UINT64 SubmitShadowBounds(ShadowModelBounds::AsyncSlot& slot, const gpu::Ticket& ticket) {
        if (PrepareShadowBoundsBuffers(slot)) slot.recordings.Clear();
        // Only the command stream is reusable. Each execution reads the current
        // skinned vertices and produces a fresh, independently fenced readback.
        const auto& list = slot.recordings.Get(shadowModelRanges, ticket.slot, skin.OutputAllocation(ticket), ticket.count,
            [&] {
                if (slot.allocator) Check12(slot.allocator->Reset(), "reset shadow bounds allocator");
                else Check12(Device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                    IID_PPV_ARGS(&slot.allocator)), "shadow bounds allocator");
            },
            [&] {
                ComPtr<ID3D12GraphicsCommandList> commands;
                Check12(Device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.allocator.Get(),
                    nullptr, IID_PPV_ARGS(&commands)), "shadow bounds list");
                RecordShadowBounds(commands.Get(), slot, ticket);
                Check12(commands->Close(), "close shadow bounds list");
                return commands;
            });
        ID3D12CommandList* lists[]{list.Get()};
        skin.Queue()->ExecuteCommandLists(1, lists);
        Check12(SignalNext(), "shadow bounds signal");
        return sequence;
    }

    std::vector<NativeShadowBounds> SkinnedShadowModelBounds(const gpu::Ticket& ticket, bool allowAsync) {
        auto& cache = modelBounds;
        const auto result = cache.history.Resolve(shadowModelRanges, geometryRevision, packed.bones,
            allowAsync, fence->GetCompletedValue(),
            [&](UINT64 value) { Wait(value); },
            [&](unsigned i) { return SubmitShadowBounds(cache.slots[i], ticket); },
            [&](unsigned i, std::vector<NativeShadowBounds>& out) {
                DecodeShadowBounds(cache.slots[i].readback.Get(), shadowModelRanges.size(), out);
            });
        // Keep the published bounds exact for seeks and export. Only the
        // working copy used as a proxy for another pose needs a margin.
        auto objects = result.objects;
        if (result.delayed) {
            for (auto& object : objects) {
                if (!object.Valid()) continue;
                for (unsigned axis = 0; axis < 3; ++axis) {
                    const float margin = (std::max)(0.25f, (object.maximum[axis] - object.minimum[axis]) * 0.03f);
                    object.minimum[axis] -= margin;
                    object.maximum[axis] += margin;
                }
            }
        }
        return objects;
    }

    void AppendAccessoryShadowBounds(MMDApp& app, std::vector<NativeShadowBounds>& objects) {
        auto& api = d3dx::Get();
        for (int i = 0; i < kModelSlotCount; ++i) {
            auto* accessory = native_mesh::RenderAccessory(app.AccessorySlot(i));
            if (!accessory || !accessory->visible || !(accessory->opacity > 0) || !accessory->mesh ||
                d3dx::MeshFvf(accessory->mesh) != (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)) continue;
            auto& mesh = GetAccessoryMesh(i, *accessory, app.Renderer()->device);
            if (mesh.vertices.empty()) continue;
            if (!mesh.shadowBounds.Valid()) mesh.shadowBounds = NativeShadowVertexBounds(
                mesh.vertices.data(), sizeof(gpu::Vertex), mesh.vertices.size());
            if (!mesh.shadowBounds.Valid()) continue;
            d3dx::D3DXMATRIXF placement{};
            EffectAccessoryWorldMatrix(app, *accessory, &placement.m[0][0]);
            NativeShadowBounds placed;
            for (unsigned n = 0; n < 8; ++n) {
                const auto point = mesh.shadowBounds.Corner(n);
                float transformed[4]{};
                api.vec3Transform(transformed, point.data(), &placement);
                placed.Include(transformed);
            }
            objects.push_back(placed);
        }
    }

    void PrepareShadowCoverage(MMDApp& app, Frame& frame, unsigned slot, const gpu::Ticket& ticket,
        bool enabled, bool allowAsync, const float world[16], const D3DMATRIX& view, const D3DMATRIX& projection,
        SceneViews* views, bool postSkinBounds) {
        InitializeShadow();
        const bool zplot = enabled && plugins::HasDx12MaterialSelectors();
        if (!enabled) {
            if (views) views->shadowSize = 0;
            modelBounds.history.Invalidate();
            frame.fittedShadowMatrix = {};
            app.DynamicShadowQuality() = 0;
            const float origin[3]{};
            shadowProjection = NativeShadowProjection(origin, app.LightDirection(), .1f, 1);
            std::memcpy(&app.LightViewProjection(), shadowProjection.data(), sizeof(shadowProjection));
            AllocateShadowTargets(slot, 1, false);
            return;
        }
        std::vector<NativeShadowBounds> objects;
        if (postSkinBounds) {
            // A fixed skeleton does not make a deformed result cacheable.
            modelBounds.history.Invalidate();
            DecodeShadowBounds(modelBounds.postSkin.readback.Get(), shadowModelRanges.size(), objects);
        } else {
            objects = SkinnedShadowModelBounds(ticket, allowAsync);
        }
        AppendAccessoryShadowBounds(app, objects);
        auto& api = d3dx::Get();
        NativeShadowBounds scene;
        for (const auto& object : objects) {
            if (!object.Valid()) continue;
            scene.Include(object.minimum.data());
            scene.Include(object.maximum.data());
        }
        float frameFocus[3]{};
        const auto source = ResolveFrameFocus(&app, int(app.CameraReferenceMode()), frameFocus);
        float focus[3]{frameFocus[0], frameFocus[1], frameFocus[2]};
        if (source == FrameFocusSource::FreeView) {
            focus[0] = app.ViewOffsetX();
            focus[1] = app.ViewOffsetY();
        }
        using Matrix = d3dx::D3DXMATRIXF;
        Matrix cameraProjection{}, worldView{}, worldClip{};
        std::memcpy(&cameraProjection, &projection, sizeof(projection));
        antialias::UnjitteredProjection(&app, &cameraProjection.m[0][0]);
        api.multiply(&worldView, reinterpret_cast<const Matrix*>(world), reinterpret_cast<const Matrix*>(&view));
        api.multiply(&worldClip, &worldView, &cameraProjection);
        const bool adaptive = app.AdaptiveShadowResolution();
        // The slider and Fine Shadow set the same world-space baseline in both
        // modes. Dynamic precision can spend an extra tier on magnified receivers.
        const unsigned limit = app.ShadowResolutionLimit();
        const unsigned maxMapSize = adaptive ? std::min(8192u, limit * 2u) : limit;
        const float baseline = NativeShadowSamplingDensity(app.LightDirection(), app.ShadowDistance(), app.ShadowMode(), limit);
        const float halfWidthLimit = (!adaptive && baseline > 0.f && std::isfinite(baseline))
            ? (std::max)(1.f, limit / (2.f * baseline))
            : INFINITY;
        const auto baseProjection = NativeShadowProjection(focus, app.LightDirection(), .1f, 1, &scene, halfWidthLimit);
        const auto coverage = adaptive
            ? FitVisibleShadowObjects(baseProjection, objects, &worldClip.m[0][0])
            : baseProjection;
        if (views && views->shadowSize) {
            views->nativeShadow = NativeShadowComparisonProjection(app.LightDirection(), app.SelfShadowMode());
            views->shadowDensity = baseline;
            // Reuse the skinned world bounds, but never perturb the primary
            // camera's fit or apply its temporal jitter to a different view.
            for (size_t i = 0; i < views->cameras.size(); ++i) {
                const auto& camera = views->cameras[i];
                if (!camera.selfShadow) continue;
                const auto wv = ViewProduct(camera.world, camera.view);
                const auto clip = ViewProduct(&wv._11, camera.projection);
                frame.views[i].shadowCoverage = adaptive
                    ? FitVisibleShadowObjects(baseProjection, objects, &clip._11) : baseProjection;
            }
        }
        float density = baseline;
        if (adaptive && scene.Valid()) {
            const float projectedPixels = std::max(width * std::abs(cameraProjection.m[0][0]),
                                                   height * std::abs(cameraProjection.m[1][1]));
            const bool orthographic = cameraProjection.m[3][3] == 1.f;
            float focusDepth = worldView.m[3][2];
            // Free-view offsets already move the eye. Applying them to the
            // rotation pivot as well changes depth when panning a tilted view.
            for (int i = 0; i < 3; ++i) focusDepth += frameFocus[i] * worldView.m[i][2];
            const float finest = NativeShadowSamplingDensity(app.LightDirection(), .1f, app.ShadowMode(), limit);
            const float capacity = (maxMapSize - 1.f) * MinimumShadowScale(coverage, scene) * .5f;
            density = ShadowLayerDensity(baseline, finest, projectedPixels * (limit / 2048.f),
                                         focusDepth, orthographic, true, true, capacity);
        }
        const auto requested = ShadowCoverageMapSize(coverage, scene, density, maxMapSize);
        AllocateShadowTargets(slot, requested, zplot);
        app.DynamicShadowQuality() = shadowFrames[slot].size;
        shadowProjection = FitShadowSamplingDensity(coverage, density, shadowFrames[slot].size);
        frame.fittedShadowMatrix = shadowProjection;
        frame.shadowFitted = true;
        std::memcpy(&app.LightViewProjection(), shadowProjection.data(), sizeof(shadowProjection));
    }
