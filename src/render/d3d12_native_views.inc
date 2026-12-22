    // One set of writable resources per view and frame slot. The slot's
    // previous commands have retired before this storage is touched.
    static constexpr auto viewRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

    static D3DMATRIX ViewProduct(const float* a, const float* b) {
        d3dx::D3DXMATRIXF left{}, right{}, product{};
        std::memcpy(&left, a, sizeof(left));
        std::memcpy(&right, b, sizeof(right));
        d3dx::Get().multiply(&product, &left, &right);
        D3DMATRIX matrix{};
        std::memcpy(&matrix, &product, sizeof(matrix));
        return matrix;
    }

    static void ArrangeViewSlots(Frame& frame, const SceneViews& batch) {
        auto& slots = frame.views;
        if (slots.size() < batch.cameras.size()) slots.resize(batch.cameras.size());
        for (size_t i = 0; i < batch.cameras.size(); ++i) {
            const auto id = batch.cameras[i].id;
            if (slots[i].id != id) {
                const auto found = std::find_if(slots.begin() + i, slots.end(),
                    [id](const auto& slot) { return slot.id == id; });
                if (found != slots.end()) std::swap(slots[i], *found);
                slots[i].id = id;
            }
            slots[i].runs.clear();
        }
        slots.resize(batch.cameras.size());
    }

    static unsigned ViewSampleMode(const D3D12SceneView& camera) {
        return camera.samples == 8 ? 3u : camera.samples == 4 ? 2u : camera.samples == 2 ? 1u : 0u;
    }

    static DXGI_FORMAT ViewDepthFormat(const D3D12SceneView& camera) {
        return camera.groundShadow ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : DXGI_FORMAT_D32_FLOAT;
    }

    unsigned viewStencilSamples = 0;
    bool ViewSamplesSupported(const D3D12SceneView& camera) {
        if (!drawPso[ViewSampleMode(camera) * 12]) return false;
        if (!camera.groundShadow || (viewStencilSamples & camera.samples)) return true;
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS quality{ViewDepthFormat(camera), camera.samples,
            D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
        if (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &quality, sizeof quality)) ||
            !quality.NumQualityLevels) return false;
        viewStencilSamples |= camera.samples;
        return true;
    }

    static bool ViewResized(const ViewResources& target, const D3D12SceneView& camera) {
        if (!target.depth) return true;
        const auto desc = target.depth->GetDesc();
        return desc.Width != camera.width || desc.Height != camera.height || desc.SampleDesc.Count != camera.samples ||
            desc.Format != ViewDepthFormat(camera);
    }
    bool ViewColorInUse(const ViewResources& target) const {
        return !target.color || !target.lease.expired() || std::any_of(viewHistory.begin(), viewHistory.end(),
            [&](const auto& old) { return old.color.Get() == target.color.Get(); });
    }

    // Check the incremental local-memory demand before allocating a group.
    // Do not query DXGI on stable frames. The driver still decides whether
    // allocations succeed if the budget changes during recording.
    bool ViewMemoryAvailable(const ViewResources* targets, unsigned slot, const SceneViews& batch, bool geometry,
                             bool outlines, bool sorting, unsigned mergeFaces) {
        std::uint64_t needed = 0;
        const auto charge = [&](std::uint64_t bytes) {
            if (bytes > UINT64_MAX - needed) return false;
            needed += bytes;
            return true;
        };
        const auto buffer = [&](ID3D12Resource* current, std::uint64_t bytes) {
            if (current && current->GetDesc().Width >= bytes) return true;
            return bytes <= UINT64_MAX - 65535 && charge((bytes + 65535) & ~UINT64(65535));
        };
        const unsigned capacity = geometry && sorting ?
            std::max(mergeFaces ? 1u : 0u, TransparentSortCapacity()) : 0;
        const auto indexBytes = UINT64(indices.size()) * sizeof(std::uint32_t);
        const auto keyBytes = (UINT64(capacity) + mergeFaces) * sizeof(AlphaKey);
        const auto readBytes = UINT64(mergeFaces) * sizeof(AlphaKey);
        if (mergeFaces && !buffer(alphaOrder.readback.Get(), readBytes * (1 + batch.cameras.size()))) return false;
        if (batch.shadowSize && viewShadowFrames[slot].size != batch.shadowSize &&
            !charge(UINT64(batch.shadowSize) * batch.shadowSize * 4)) return false;
        for (size_t i = 0; i < batch.cameras.size(); ++i) {
            const auto& target = targets[i];
            const auto& camera = batch.cameras[i];
            const auto texture = [&](DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, unsigned samples) {
                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                desc.Width = camera.width;
                desc.Height = camera.height;
                desc.DepthOrArraySize = desc.MipLevels = 1;
                desc.SampleDesc.Count = samples;
                desc.Format = format;
                desc.Flags = flags;
                const auto bytes = Device()->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
                return bytes != UINT64_MAX && charge(bytes);
            };
            const bool resize = ViewResized(target, camera);
            if (batch.readback) {
                const auto pitch = (UINT64(camera.width) * 4 + 255) & ~UINT64(255);
                if (!buffer(nullptr, pitch * camera.height)) return false;
            }
            if (resize && !texture(ViewDepthFormat(camera), D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, camera.samples))
                return false;
            if (resize && camera.samples > 1 &&
                !texture(DXGI_FORMAT_B8G8R8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, camera.samples))
                return false;
            if ((resize || ViewColorInUse(target)) &&
                !texture(DXGI_FORMAT_B8G8R8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1)) return false;
            if (capacity && (indexBytes + keyBytes + readBytes > camera.maximumSortBytes ||
                !buffer(target.indices.Get(), indexBytes) || !buffer(target.keys.Get(), keyBytes))) return false;
            if (geometry && outlines && !viewModels.empty() &&
                !buffer(target.edges.Get(), packed.vertices.size() * sizeof(gpu::Output))) return false;
        }
        if (!needed) return true;
        if (!viewAdapter) {
            ComPtr<IDXGIFactory4> factory;
            if (FAILED(graphics_runtime::CreateFactory2(0, IID_PPV_ARGS(&factory))) ||
                FAILED(factory->EnumAdapterByLuid(Device()->GetAdapterLuid(), IID_PPV_ARGS(&viewAdapter))))
                return true;
        }
        DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
        if (FAILED(viewAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage)) ||
            !usage.Budget) return true;
        return usage.CurrentUsage < usage.Budget && needed <= usage.Budget - usage.CurrentUsage;
    }

    void PrepareViewTarget(ViewResources& target, const D3D12SceneView& camera,
                           ID3D12GraphicsCommandList* commands) {
        const auto heap = [&](ComPtr<ID3D12DescriptorHeap>& resource, D3D12_DESCRIPTOR_HEAP_TYPE type) {
            if (resource) return;
            const D3D12_DESCRIPTOR_HEAP_DESC desc{type, 1};
            Check12(Device()->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&resource)), "view descriptor heap");
        };
        heap(target.rtvs, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        heap(target.dsvs, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = camera.width;
        desc.Height = camera.height;
        desc.MipLevels = desc.DepthOrArraySize = desc.SampleDesc.Count = 1;
        D3D12_HEAP_PROPERTIES memory{};
        memory.Type = D3D12_HEAP_TYPE_DEFAULT;
        const bool resize = ViewResized(target, camera);
        if (resize) {
            desc.SampleDesc.Count = camera.samples;
            desc.Format = ViewDepthFormat(camera);
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = desc.Format;
            clear.DepthStencil.Depth = 1.f;
            Check12(Device()->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(&target.depth)), "view depth");
            Device()->CreateDepthStencilView(target.depth.Get(), nullptr, target.dsvs->GetCPUDescriptorHandleForHeapStart());
            target.multisample.Reset();
            if (camera.samples > 1) {
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                Check12(Device()->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&target.multisample)), "view MSAA color");
                Device()->CreateRenderTargetView(target.multisample.Get(), nullptr,
                    target.rtvs->GetCPUDescriptorHandleForHeapStart());
            }
            desc.SampleDesc.Count = 1;
        }
        // A repeated swapchain slot can still be the last successful image
        // of this or another camera. Preserve that image for all consumers.
        const auto write = target.multisample ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (resize || ViewColorInUse(target)) {
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            Check12(Device()->CreateCommittedResource(&memory, D3D12_HEAP_FLAG_NONE, &desc,
                write, nullptr, IID_PPV_ARGS(&target.color)), "view color");
            target.lease.reset();
            if (!target.multisample)
                Device()->CreateRenderTargetView(target.color.Get(), nullptr, target.rtvs->GetCPUDescriptorHandleForHeapStart());
        } else {
            auto barrier = Barrier(target.color.Get(), viewRead, write);
            commands->ResourceBarrier(1, &barrier);
        }
    }

    ID3D12Resource* ViewVertices(ID3D12GraphicsCommandList* commands, ViewResources& target,
                                 const D3D12SceneView& camera, const dx12_detail::ViewportMeshSource& mesh,
                                 bool outlines) {
        if (!outlines || viewModels.empty()) return mesh.vertices;
        auto& materials = viewMaterials;
        materials = packed.materials;
        for (const auto& model : viewModels) {
            const float distance = model.anchor.Distance(camera.world, camera.eye);
            if (!std::isfinite(distance) || model.first > materials.size() || model.count > materials.size() - model.first)
                throw std::runtime_error("Invalid camera outline");
            for (unsigned i = 0; i < model.count; ++i) materials[model.first + i].edgeDistance = distance;
        }
        const auto bytes = materials.size() * sizeof(gpu::Material);
        Buffer(target.materials, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        WriteUpload(target.materials.Get(), materials.data(), 0, bytes);
        if (!Buffer(target.edges, UINT64(mesh.ticket.count) * sizeof(gpu::Output), D3D12_HEAP_TYPE_DEFAULT,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) {
            auto barrier = Barrier(target.edges.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            commands->ResourceBarrier(1, &barrier);
        }
        if (!skin.RecordViewEdges(mesh.ticket, commands, target.materials.Get(), unsigned(materials.size()),
                                  packed.parameters.positionPrefix, target.edges.Get()))
            throw std::runtime_error(skin.Error());
        auto barrier = Barrier(target.edges.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        commands->ResourceBarrier(1, &barrier);
        return target.edges.Get();
    }

    void SortViewIndices(ID3D12GraphicsCommandList* commands, ViewResources& target,
                         const dx12_detail::ViewportMeshSource& mesh, const D3DMATRIX& wv,
                         unsigned capacity, unsigned faces) {
        const auto bytes = mesh.count * sizeof(std::uint32_t);
        if (!Buffer(target.indices, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) {
            auto barrier = Barrier(target.indices.Get(), kSceneIndices, D3D12_RESOURCE_STATE_COPY_DEST);
            commands->ResourceBarrier(1, &barrier);
        }
        auto* index = target.indices.Get();
        commands->CopyBufferRegion(index, 0, mesh.authoredIndices, 0, bytes);
        auto barrier = Barrier(index, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        commands->ResourceBarrier(1, &barrier);
        SortTransparent(commands, mesh, target.keys, index, wv, capacity, faces);
        barrier = Barrier(index, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, kSceneIndices);
        commands->ResourceBarrier(1, &barrier);
    }

    // The queue finishes sampling one view before the next shadow write.
    // Reuse the depth allocation, never another camera's projection or ZPlot.
    void PrepareViewShadow(unsigned slot, unsigned size) {
        AllocateShadowTargets(slot, size, false, true);
        auto handle = srvs->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += (ViewShadowStart + slot) * srvStep;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = 1;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        Device()->CreateShaderResourceView(viewShadowFrames[slot].depth.Get(), &srv, handle);
    }

    void RecordViewShadow(unsigned slot, ID3D12GraphicsCommandList* commands,
                          const dx12_detail::ViewportMeshSource& mesh, const SceneViews& batch,
                          const ViewResources& target, Constants& value) {
        const auto& shadow = viewShadowFrames[slot];
        auto dsv = dsvs->GetCPUDescriptorHandleForHeapStart();
        dsv.ptr += (9 + slot) * Device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        const auto projection = FitShadowSamplingDensity(target.shadowCoverage, batch.shadowDensity, shadow.size);
        std::copy(projection.begin(), projection.end(), value.shadowProjection);
        d3dx::D3DXMATRIXF inverse{};
        auto& api = d3dx::Get();
        if (!api.inverse(&inverse, nullptr, reinterpret_cast<const d3dx::D3DXMATRIXF*>(projection.data())))
            throw std::runtime_error("Invalid camera shadow projection");
        api.multiply(reinterpret_cast<d3dx::D3DXMATRIXF*>(value.shadowToNative), &inverse,
                     reinterpret_cast<const d3dx::D3DXMATRIXF*>(batch.nativeShadow.data()));
        ShadowConstants c{};
        std::copy(projection.begin(), projection.end(), c.projection);
        auto barrier = Barrier(shadow.depth.Get(), shadowRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        commands->ResourceBarrier(1, &barrier);
        commands->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        DrawStockShadow(commands, dsv, shadow.size, c, mesh.vertices, mesh.authoredIndices);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        commands->ResourceBarrier(1, &barrier);
    }

    using ViewExclusions = std::array<bool, kModelSlotCount + 255>;

    void DrawSceneView(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands, ViewResources& target,
                       const D3D12SceneView& camera, const D3DMATRIX& wv, const D3DMATRIX& wvp,
                       const dx12_detail::ViewportMeshSource& mesh, unsigned sortCapacity, bool outlines,
                       const SceneViews& views, const GroundShadow* ground, const ViewExclusions* exclude) {
        const auto bytes = mesh.count * sizeof(std::uint32_t);
        if (sortCapacity && target.runs.empty()) SortViewIndices(commands, target, mesh, wv, sortCapacity, 0);
        auto* index = sortCapacity || !target.runs.empty() ? target.indices.Get() : mesh.authoredIndices;
        const auto vertices = ViewVertices(commands, target, camera, mesh, outlines)->GetGPUVirtualAddress();
        const bool selfShadow = views.shadowSize && camera.selfShadow;
        auto value = GeometryConstants(wvp, wv, camera.world, camera.view, camera.projection,
                                       camera.width, camera.height, selfShadow);
        if (selfShadow) {
            RecordViewShadow(slot, commands, mesh, views, target, value);
            const auto rtv = target.rtvs->GetCPUDescriptorHandleForHeapStart();
            const auto dsv = target.dsvs->GetCPUDescriptorHandleForHeapStart();
            commands->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        }
        // The stock auxiliary path uses classic hulls.
        value.outlineViewport[2] = value.outlineViewport[3] = 0.f;
        std::vector<size_t> solid;
        UploadGeometryConstants(target.constants, value, &solid);
        MmsDx12GeometrySurfaceV1 depth{};
        if (ground) {
            depth.format = ViewDepthFormat(camera);
            depth.samples = {camera.samples, 0};
            UploadGroundConstants(target.projectedConstants, value, *ground, camera.view);
        }
        SetScriptViewport(commands, camera.width, camera.height, .5f);
        SetGeometryHeaps(frame, commands);
        commands->SetGraphicsRootSignature(drawRoot.Get());
        commands->SetGraphicsRootShaderResourceView(0, vertices);
        commands->SetGraphicsRootShaderResourceView(3, vertices);
        commands->SetGraphicsRootShaderResourceView(15, frame.geometrySource);
        BindShadow(commands, slot, !selfShadow, selfShadow);
        const D3D12_INDEX_BUFFER_VIEW buffer{index->GetGPUVirtualAddress(), UINT(bytes), DXGI_FORMAT_R32_UINT};
        commands->IASetIndexBuffer(&buffer);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        GeometryBatch batch{Device(), anisoPointMipSupported};
        const auto mode = ViewSampleMode(camera) * 12;
        const auto submit = [&](const Draw& draw, size_t offset, bool edge) {
            const auto pipeline = mode + GeometryPipelineIndex(draw, edge, false) +
                                  (environment.wireframe ? 6 : 0);
            BindDrawTextures(commands, draw, slot, false);
            DrawMaterialGeometry(frame, slot, commands, draw, batch, target.constants->GetGPUVirtualAddress() + offset,
                                 nullptr, ground ? MainStencilPipeline(pipeline, depth).pso.Get() : drawPso[pipeline].Get());
        };
        if (ground) {
            for (size_t i = 0; i < draws.size(); ++i)
                if (EligibleDraw(draws[i], DrawPhase::EarlyAccessory, ground, views.accessorySplit) &&
                    draws[i].materialAmbient[3] > 0.f)
                    submit(draws[i], i * 2 * constantStride, false);
            // Project original material ranges, even when the camera has
            // reordered transparent triangles across material boundaries.
            const D3D12_INDEX_BUFFER_VIEW authored{mesh.authoredIndices->GetGPUVirtualAddress(), UINT(bytes),
                                                   DXGI_FORMAT_R32_UINT};
            commands->IASetIndexBuffer(&authored);
            const auto& base = MainStencilPipeline(mode + 1, depth).desc;
            const auto& pipeline = GroundShadowPipeline(base, ground->blend, false);
            commands->OMSetStencilRef(2);
            const auto project = [&](size_t i) {
                const auto& draw = draws[i];
                BindDrawTextures(commands, draw, slot, true);
                DrawMaterialGeometry(frame, slot, commands, draw, batch, target.projectedConstants->GetGPUVirtualAddress() +
                    ground->constantsByDraw[i] * constantStride, nullptr, pipeline.pso.Get());
            };
            for (auto i : ground->accessoryDraws) project(i);
            for (size_t i = 0; i < draws.size(); ++i)
                if (EligibleDraw(draws[i], DrawPhase::ProjectedModel, ground, views.accessorySplit)) project(i);
            commands->OMSetStencilRef(0);
            commands->IASetIndexBuffer(&buffer);
        }
        for (auto phase : {DrawPhase::Opaque, DrawPhase::Transparent, DrawPhase::Edge}) {
            const bool edge = phase == DrawPhase::Edge;
            if (edge && exclude) continue; // Plugin cameras have no host eye-distance input.
            size_t first = SIZE_MAX;
            const auto flush = [&](size_t end) {
                if (first == SIZE_MAX) return;
                for (const auto& run : target.runs) {
                    if (run.draw < first || run.draw >= end) continue;
                    Draw part = draws[run.draw];
                    part.first = run.first;
                    part.count = run.count;
                    submit(part, run.draw * 2 * constantStride, false);
                }
                first = SIZE_MAX;
            };
            for (size_t i = 0; i < draws.size(); ++i) {
                const auto& draw = draws[i];
                if (exclude && (*exclude)[(draw.accessory ? kModelSlotCount : 0) + draw.modelSlot]) continue;
                const bool solidPass = phase == DrawPhase::Opaque && !solid.empty() && solid[i] &&
                    !EligibleDraw(draw, DrawPhase::EarlyAccessory, ground, views.accessorySplit);
                if ((!solidPass && !EligibleDraw(draw, phase, ground, views.accessorySplit)) ||
                    draw.materialAmbient[3] <= 0.f) continue;
                if (phase == DrawPhase::Transparent && !target.runs.empty() && !draw.accessory && !draw.additive) {
                    if (first == SIZE_MAX) first = i;
                    continue;
                }
                flush(i);
                submit(draw, solidPass ? solid[i] : (i * 2 + unsigned(edge)) * constantStride, edge);
            }
            flush(draws.size());
        }
    }

    void RetainSceneView(Frame& frame, SceneViews& batch, ViewResources& target,
                         const D3D12SceneImage& image, const ViewHistory& current) {
        const auto& time = current.time;
        auto lease = std::make_shared<ViewLease>();
        lease->id = image.id;
        lease->deviceGeneration = generation;
        lease->frameSerial = frame.renderSerial;
        lease->scene = time.scene;
        lease->revision = time.revision;
        lease->physicsStep = time.physicsStep;
        lease->reset = time.reset;
        lease->seconds = time.seconds;
        lease->width = image.width;
        lease->height = image.height;
        lease->samples = current.samples;
        lease->selfShadow = current.selfShadow;
        lease->groundShadow = current.groundShadow;
        std::copy_n(image.worldViewProjection, 16, lease->worldViewProjection.begin());
        lease->color = target.color;
        lease->fence = fence;
        if (batch.readback) {
            const auto desc = target.color->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
            UINT64 bytes = 0;
            Device()->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &bytes);
            if (!bytes || bytes == UINT64_MAX || layout.Offset || layout.Footprint.RowPitch < image.width * 4)
                throw std::runtime_error("Invalid camera image footprint");
            lease->pitch = layout.Footprint.RowPitch;
            Buffer(lease->pixels, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            // The caller can drop its last lease immediately after publication.
            // The recording slot must still own the destination until its fence.
            frame.retained.emplace_back(lease->pixels.Get());
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = target.color.Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource = lease->pixels.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = layout;
            auto barrier = Barrier(target.color.Get(), viewRead, D3D12_RESOURCE_STATE_COPY_SOURCE);
            image.commands->ResourceBarrier(1, &barrier);
            image.commands->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            image.commands->ResourceBarrier(1, &barrier);
        }
        target.lease = lease;
        batch.pending.push_back(std::move(lease));
    }

    D3DMATRIX RecordViewColor(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands,
                              ViewResources& target, const D3D12SceneView& camera,
                              const dx12_detail::ViewportMeshSource* mesh, const float clear[4],
                              unsigned capacity, bool outlines, const SceneViews& batch,
                              const GroundShadow* projected, const ViewExclusions* exclude) {
        PrepareViewTarget(target, camera, commands);
        const auto rtv = target.rtvs->GetCPUDescriptorHandleForHeapStart();
        const auto dsv = target.dsvs->GetCPUDescriptorHandleForHeapStart();
        commands->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        commands->ClearRenderTargetView(rtv, clear, 0, nullptr);
        const auto flags = camera.groundShadow ? D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL : D3D12_CLEAR_FLAG_DEPTH;
        commands->ClearDepthStencilView(dsv, flags, 1.f, 0, 0, nullptr);
        const auto wv = ViewProduct(camera.world, camera.view);
        const auto wvp = ViewProduct(&wv._11, camera.projection);
        if (mesh) DrawSceneView(frame, slot, commands, target, camera, wv, wvp, *mesh, capacity, outlines,
                                batch, camera.groundShadow ? projected : nullptr, exclude);
        if (target.multisample) {
            auto source = Barrier(target.multisample.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                  D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
            commands->ResourceBarrier(1, &source);
            commands->ResolveSubresource(target.color.Get(), 0, target.multisample.Get(), 0,
                                         DXGI_FORMAT_B8G8R8A8_UNORM);
            std::swap(source.Transition.StateBefore, source.Transition.StateAfter);
            commands->ResourceBarrier(1, &source);
        }
        auto barrier = Barrier(target.color.Get(), target.multisample ? D3D12_RESOURCE_STATE_RESOLVE_DEST :
                               D3D12_RESOURCE_STATE_RENDER_TARGET, viewRead);
        commands->ResourceBarrier(1, &barrier);
        return wvp;
    }

    static MmsResult MMS_CALL RecordPluginView(void* context, const MmsDx12SceneViewV1* request,
                                                MmsDx12FrameLayerV1* out) noexcept {
        if (!context || !request || !out || request->h.size < sizeof(*request) || out->h.size < sizeof(*out))
            return MMS_E_ARGUMENT;
        if (request->h.major != 1 || request->h.minor || out->h.major != 1 || out->h.minor) return MMS_E_VERSION;
        auto& replay = *static_cast<OffscreenReplay*>(context);
        if (replay.samplerThread != GetCurrentThreadId()) return MMS_E_THREAD;
        if (!replay.scene || !replay.scene->commands) return MMS_E_NOT_READY;
        auto& frame = replay.frame;
        if (frame.recordingOffscreen) return MMS_E_BUSY;
        if (frame.scriptRecordingError) return MMS_E_FAILED;
        const auto finite = [](const auto& v) {
            return std::all_of(std::begin(v), std::end(v), [](float x) { return std::isfinite(x); });
        };
        if (!request->width || !request->height || request->width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            request->height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || request->reserved ||
            !finite(request->view) || !finite(request->projection) || !finite(request->clearColor) ||
            request->excludeCount > MMS_DX12_SCENE_VIEW_EXCLUDE_MAX || (request->excludeCount && !request->exclude))
            return MMS_E_ARGUMENT;
        if (request->flags || (request->samples != 1 && request->samples != 2 &&
            request->samples != 4 && request->samples != 8)) return MMS_E_UNSUPPORTED;
        ViewExclusions exclude{};
        for (uint32_t i = 0; i < request->excludeCount; ++i) {
            const auto& item = request->exclude[i];
            const bool accessory = item.objectKind == MMS_DX12_OBJECT_ACCESSORY;
            if ((!accessory && item.objectKind != MMS_DX12_OBJECT_MODEL) ||
                item.objectSlot >= (accessory ? 255u : kModelSlotCount)) return MMS_E_ARGUMENT;
            exclude[(accessory ? kModelSlotCount : 0) + item.objectSlot] = true;
        }
        if (frame.pluginViewCount >= MMS_DX12_SCENE_VIEW_MAX) return MMS_E_MEMORY;
        frame.recordingOffscreen = true;
        struct Guard { bool& recording; ~Guard() { recording = false; } } guard{frame.recordingOffscreen};
        bool recording = false;
        try {
            auto& native = replay.native;
            SceneViews batch{};
            auto& camera = batch.cameras.emplace_back();
            camera.width = request->width;
            camera.height = request->height;
            camera.samples = request->samples;
            std::copy_n(replay.scene->world, 16, camera.world);
            std::copy_n(request->view, 16, camera.view);
            std::copy_n(request->projection, 16, camera.projection);
            if (!native.ViewSamplesSupported(camera)) return MMS_E_UNSUPPORTED;
            const bool sorting = replay.viewMesh && native.alphaOrder.precision != TransparentSortPrecision::Off;
            if (frame.pluginViewCount == frame.pluginViews.size()) frame.pluginViews.emplace_back();
            auto& target = frame.pluginViews[frame.pluginViewCount];
            if (!native.ViewMemoryAvailable(&target, replay.slot, batch, replay.viewMesh != nullptr, false, sorting, 0))
                return MMS_E_MEMORY;
            const auto capacity = sorting ? native.TransparentSortCapacity() : 0;
            ++frame.pluginViewCount;
            auto* commands = replay.scene->commands;
            recording = true;
            native.RecordViewColor(frame, replay.slot, commands, target, camera, replay.viewMesh, request->clearColor,
                                   capacity, false, batch, nullptr, &exclude);
            commands->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
            Check12(native.Device()->GetDeviceRemovedReason(), "plugin camera device removed");
            MmsDx12FrameLayerV1 result{};
            result.h = {sizeof(result), 1, 0};
            result.color = target.color.Get();
            result.colorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
            result.colorState = viewRead;
            result.width = camera.width;
            result.height = camera.height;
            result.opacity = 1.f;
            *out = result;
            return MMS_OK;
        } catch (...) {
            // A partially recorded list cannot be published, even if the
            // caller ignores a failure. Preflight errors leave it untouched.
            if (recording) frame.scriptRecordingError = std::current_exception();
            return recording ? MMS_E_FAILED : MMS_E_MEMORY;
        }
    }

    void RecordSceneViews(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands,
                          SceneViews& batch, const ViewportFrameTime& time,
                          const dx12_detail::ViewportMeshSource* mesh, const float clear[4],
                          bool sorting, bool outlines, const GroundShadow* projected, std::vector<ViewHistory>& pending) {
        pending.reserve(batch.cameras.size());
        if (batch.shadowSize) PrepareViewShadow(slot, batch.shadowSize);
        const unsigned capacity = mesh && sorting ? TransparentSortCapacity() : 0;
        for (size_t i = 0; i < batch.cameras.size(); ++i) {
            const auto& camera = batch.cameras[i];
            auto& target = frame.views[i];
            const auto wvp = RecordViewColor(frame, slot, commands, target, camera, mesh, clear,
                                             capacity, outlines, batch, projected, nullptr);

            const bool selfShadow = batch.shadowSize && camera.selfShadow;
            const auto previous = std::find_if(viewHistory.begin(), viewHistory.end(), [&](const auto& old) {
                return old.id == camera.id && old.width == camera.width && old.height == camera.height &&
                    old.selfShadow == selfShadow && old.groundShadow == camera.groundShadow &&
                    camera.samples == old.samples && time.revision == old.time.revision && time.ContinuousDeformation(old.time);
            });
            const bool valid = previous != viewHistory.end();
            if (valid) frame.retained.emplace_back(previous->color.Get());
            pending.push_back({camera.id, camera.width, camera.height, camera.samples, selfShadow, camera.groundShadow,
                               time, {}, target.color});
            std::memcpy(pending.back().wvp.data(), &wvp, sizeof(wvp));
            const D3D12SceneImage image{camera.id, generation, frame.renderSerial, time.physicsStep, time.seconds,
                camera.width, camera.height, target.color.Get(), valid ? previous->color.Get() : nullptr,
                pending.back().wvp.data(), valid ? previous->wvp.data() : nullptr, commands};
            Check12(Device()->GetDeviceRemovedReason(), "native camera device removed");
            if (!batch.record(batch.user, image)) throw std::runtime_error("Scene view recording cancelled");
            if (batch.lease) RetainSceneView(frame, batch, target, image, pending.back());
        }
    }
