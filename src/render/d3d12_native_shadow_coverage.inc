    struct ShadowModelBounds {
        struct AsyncSlot {
            ComPtr<ID3D12Resource> gpu, reset, readback;
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> list;
            size_t capacity = 0;
            UINT64 pendingFence = 0;
            size_t pendingCount = 0;
            size_t pendingBytes = 0;
            uint64_t pendingRevision = 0;
        };
        std::array<AsyncSlot, 2> slots;
        unsigned writeCursor = 0;
        uint64_t revision = 0;
        std::vector<VertexRange> ranges;
        std::vector<gpu::Bone> bones;
        std::vector<NativeShadowBounds> objects;
    } modelBounds;

    static void DecodeShadowBounds(ID3D12Resource* readback, size_t count, size_t bytes,
                                   bool expandConservative, std::vector<NativeShadowBounds>& out) {
        using Keys = std::array<uint32_t, 8>;
        out.assign(count, NativeShadowBounds{});
        void* mapped = nullptr;
        D3D12_RANGE read{0, bytes};
        Check12(readback->Map(0, &read, &mapped), "read skinned shadow bounds");
        const auto* keys = static_cast<const Keys*>(mapped);
        for (size_t i = 0; i < count; ++i) {
            if (keys[i][0] > keys[i][3]) continue;
            for (unsigned axis = 0; axis < 6; ++axis) {
                const auto key = keys[i][axis];
                const uint32_t bits = key & 0x80000000u ? key ^ 0x80000000u : ~key;
                auto& point = axis < 3 ? out[i].minimum : out[i].maximum;
                std::memcpy(&point[axis % 3], &bits, sizeof(bits));
            }
            if (expandConservative && out[i].Valid()) {
                for (unsigned axis = 0; axis < 3; ++axis) {
                    const float margin = (std::max)(0.25f, (out[i].maximum[axis] - out[i].minimum[axis]) * 0.03f);
                    out[i].minimum[axis] -= margin;
                    out[i].maximum[axis] += margin;
                }
            }
        }
        D3D12_RANGE noWrite{};
        readback->Unmap(0, &noWrite);
    }

    const std::vector<NativeShadowBounds>& SkinnedShadowModelBounds(const gpu::Ticket& ticket, bool allowAsync) {
        auto& cache = modelBounds;
        if (shadowModelRanges.empty()) {
            cache.ranges.clear();
            cache.objects.clear();
            return cache.objects;
        }
        // Harvest any completed async slot first without blocking.
        const UINT64 completed = fence->GetCompletedValue();
        for (auto& s : cache.slots) {
            if (s.pendingFence != 0 && completed >= s.pendingFence) {
                if (s.pendingCount == shadowModelRanges.size() && s.readback) {
                    DecodeShadowBounds(s.readback.Get(), s.pendingCount, s.pendingBytes, allowAsync, cache.objects);
                    cache.revision = s.pendingRevision;
                }
                s.pendingFence = 0;
            }
        }
        // The revision covers vertex/morph/simulation updates. Bone changes alone
        // also move the skinned body. A resting pose needs no GPU readback.
        if (geometryRevision && geometryRevision == cache.revision && cache.ranges == shadowModelRanges &&
            cache.bones.size() == packed.bones.size() && (cache.bones.empty() ||
            std::memcmp(cache.bones.data(), packed.bones.data(), cache.bones.size() * sizeof(gpu::Bone)) == 0))
            return cache.objects;

        // Pick an idle slot (or wait only for the oldest slot if both are still in flight).
        auto& slot = cache.slots[cache.writeCursor];
        cache.writeCursor = (cache.writeCursor + 1u) % static_cast<unsigned>(cache.slots.size());
        if (slot.pendingFence != 0) {
            Wait(slot.pendingFence);
            if (slot.pendingCount == shadowModelRanges.size() && slot.readback) {
                DecodeShadowBounds(slot.readback.Get(), slot.pendingCount, slot.pendingBytes, allowAsync, cache.objects);
                cache.revision = slot.pendingRevision;
            }
            slot.pendingFence = 0;
        }

        // The first six ordered float keys are XYZ min/max. Two unused words
        // keep every root UAV address 32-byte aligned.
        using Keys = std::array<uint32_t, 8>;
        const size_t bytes = shadowModelRanges.size() * sizeof(Keys);
        if (shadowModelRanges.size() > slot.capacity) {
            std::vector<Keys> reset(shadowModelRanges.size(), Keys{~0u,~0u,~0u,0,0,0,0,0});
            Upload(slot.reset, reset.data(), bytes);
            Buffer(slot.gpu, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            Buffer(slot.readback, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            slot.capacity = shadowModelRanges.size();
        }
        if (!slot.allocator) {
            Check12(Device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&slot.allocator)), "shadow bounds allocator");
            Check12(Device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.allocator.Get(),
                nullptr, IID_PPV_ARGS(&slot.list)), "shadow bounds list");
        } else {
            Check12(slot.allocator->Reset(), "reset shadow bounds allocator");
            Check12(slot.list->Reset(slot.allocator.Get(), nullptr), "reset shadow bounds list");
        }
        auto* list = slot.list.Get();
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
            if (uint64_t(range.first) + range.count > ticket.count) throw std::runtime_error("invalid skinned shadow range");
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
        Check12(list->Close(), "close shadow bounds list");
        ID3D12CommandList* lists[]{list};
        skin.Queue()->ExecuteCommandLists(1, lists);
        Check12(skin.Queue()->Signal(fence.Get(), ++sequence), "shadow bounds signal");
        slot.pendingFence = sequence;
        slot.pendingCount = shadowModelRanges.size();
        slot.pendingBytes = bytes;
        slot.pendingRevision = geometryRevision;

        const bool canDefer = allowAsync && cache.objects.size() == shadowModelRanges.size();
        if (!canDefer) {
            Wait(sequence);
            DecodeShadowBounds(slot.readback.Get(), slot.pendingCount, slot.pendingBytes, false, cache.objects);
            slot.pendingFence = 0;
            cache.revision = geometryRevision;
        }
        cache.ranges = shadowModelRanges;
        cache.bones = packed.bones;
        return cache.objects;
    }

    void PrepareShadowCoverage(MMDApp& app, Frame& frame, unsigned slot, const gpu::Ticket& ticket,
        bool enabled, const float world[16], const D3DMATRIX& view, const D3DMATRIX& projection) {
        InitializeShadow();
        const bool zplot = enabled && plugins::HasDx12MaterialSelectors();
        if (!enabled) {
            frame.fittedShadowMatrix = {};
            const float origin[3]{};
            shadowProjection = NativeShadowProjection(origin, app.LightDirection(), .1f, 1);
            std::memcpy(&app.LightViewProjection(), shadowProjection.data(), sizeof(shadowProjection));
            AllocateShadowTargets(slot, 1, false);
            return;
        }
        std::vector<NativeShadowBounds> objects = SkinnedShadowModelBounds(ticket, app.PlaybackActive());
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
        NativeShadowBounds scene;
        for (const auto& object : objects) {
            if (!object.Valid()) continue;
            scene.Include(object.minimum.data());
            scene.Include(object.maximum.data());
        }
        float focus[3]{};
        if (ResolveFrameFocus(&app, int(app.CameraReferenceMode()), focus) == FrameFocusSource::FreeView) {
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
        const auto baseProjection = NativeShadowProjection(focus, app.LightDirection(), .1f, 1, &scene);
        const auto coverage = adaptive
            ? FitVisibleShadowObjects(baseProjection, objects, &worldClip.m[0][0])
            : baseProjection;
        const auto limit = app.ShadowResolutionLimit();
        const float density = NativeShadowSamplingDensity(app.LightDirection(), app.ShadowDistance(), app.ShadowMode(), limit);
        const unsigned maxMapSize = adaptive ? std::min(8192u, limit * 2u) : limit;
        const auto requested = ShadowCoverageMapSize(coverage, scene, density, maxMapSize);
        AllocateShadowTargets(slot, requested, zplot);
        shadowProjection = FitShadowSamplingDensity(coverage, density, shadowFrames[slot].size);
        frame.fittedShadowMatrix = shadowProjection;
        std::memcpy(&app.LightViewProjection(), shadowProjection.data(), sizeof(shadowProjection));
    }
