    bool TryRecordRr(const MmsDx12ViewportFrameV1_3& viewport,
                     const MmsDx12ViewportFrameV1_8& scene, const MmsDx12ViewportFrameV1_1& extended,
                     Slot& slot, const std::vector<D3D12_RAYTRACING_GEOMETRY_DESC>& geometry,
                     const Constants& values, const XMFLOAT4X4& wvp,
                     const MmsDx12ViewportMaterialIdentityV1* identities, const std::filesystem::path& runtime,
                     uint32_t accumulationLimit) {
        const auto& frame = extended.base;
        rrStage = "check RR availability";
        if (!rrTracePso || rrUnavailable || !identities) return false;
        auto* commands = frame.commands;
        rrStage = "initialize NGX";
        if (!rrDevice) {
            auto session = std::make_shared<RrDevice>();
            if (!session->Initialize(device.Get(), runtime)) {
                rrStatus = uint32_t(session->status);
                rrUnavailable = true;
                return false;
            }
            rrDevice = std::move(session);
        }
        const bool recreate = !rrFeature ||
            rrFeature->outputWidth != frame.width || rrFeature->outputHeight != frame.height;
        rrStage = "create NGX feature";
        if (recreate) {
            ComPtr<RrFeature> candidate;
            candidate.Attach(new RrFeature(rrDevice));
            if (frame.retain(frame.lifetime, candidate.Get()) != MMS_OK ||
                !candidate->Create(frame)) {
                rrStatus = uint32_t(candidate->status);
                rrFailureWidth = frame.width;
                rrFailureHeight = frame.height;
                return false;
            }
            rrFeature = std::move(candidate);
            rrTopology = 0;
            rrRevision = 0;
            rrStaticFrames = 0;
        } else if (frame.retain(frame.lifetime, rrFeature.Get()) != MMS_OK) return false;

        uint64_t topology = 14695981039346656037ull;
        const auto hash = [&](uint32_t value) { topology = (topology ^ value) * 1099511628211ull; };
        hash(frame.vertexCount);
        hash(frame.vertexStride);
        for (uint32_t i = 0; i < extended.materialCount; ++i) {
            hash(identities[i].modelSlot);
            hash(identities[i].materialIndex);
            hash(extended.materials[i].indexCount);
            hash(extended.materials[i].flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY);
            if (identities[i].modelPath)
                for (const auto* c = identities[i].modelPath; *c; ++c) hash(*c);
        }
        const UINT64 bytes = UINT64(frame.vertexCount) * frame.vertexStride;
        constexpr auto computeRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        rrStage = "allocate prior vertices";
        if (!rrPreviousVertices || rrPreviousVertices->GetDesc().Width < bytes) {
            rrPreviousVertices = MakeBuffer(device.Get(), bytes, D3D12_HEAP_TYPE_DEFAULT, computeRead,
                D3D12_RESOURCE_FLAG_NONE);
            rrTopology = 0;
        }

        RrConstants cb{};
        cb.trace = values;
        cb.trace.width = rrFeature->width;
        cb.trace.height = rrFeature->height;
        cb.trace.settings.denoisePasses = 0;
        cb.trace.useHistory = 0;
        cb.trace.historyFrames = rrSequence;
        cb.wvp = wvp;
        const bool reset = rrTopology != topology;
        cb.previousWvp = reset ? wvp : rrPreviousWvp;
        const uint32_t phase = (rrSequence & 31) + 1;
        cb.jitter = {RrHalton(phase, 2), RrHalton(phase, 3)};

        const auto descriptorStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const auto offset = SIZE_T(rrDescriptorBase) * descriptorStep;
        const auto cpu = slot.textures->GetCPUDescriptorHandleForHeapStart();
        const auto gpu = slot.textures->GetGPUDescriptorHandleForHeapStart();
        const D3D12_GPU_DESCRIPTOR_HANDLE guideTable{gpu.ptr + offset};
        auto& gpuFrame = rrSlots[frame.slot];
        rrStage = "allocate RR guides";
        gpuFrame.Prepare(device.Get(), *rrFeature.Get(), {cpu.ptr + offset});
        const D3D12_RANGE noRead{0, 0};
        void* mapped;
        Check(gpuFrame.constants->Map(0, &noRead, &mapped));
        std::memcpy(mapped, &cb, sizeof(cb));
        gpuFrame.constants->Unmap(0, nullptr);

        IUnknown* retained[]{slot.materials.Get(), slot.textures.Get(), environment.Get(),
            rrTraceRoot.Get(), rrTracePso.Get(), rrCompositeRoot.Get(), rrCompositePso.Get(),
            rrPreviousVertices.Get(), gpuFrame.constants.Get()};
        for (auto* resource : retained)
            if (frame.retain(frame.lifetime, resource) != MMS_OK) return false;
        for (auto& image : gpuFrame.images)
            if (frame.retain(frame.lifetime, image.Get()) != MMS_OK) return false;
        rrStage = "build RR acceleration structure";
        if (BuildDxr(frame, slot, geometry) != MMS_OK) return false;

        commands->SetComputeRootSignature(rrTraceRoot.Get());
        commands->SetPipelineState(rrTracePso.Get());
        BindTraceScene(frame, slot);
        commands->SetComputeRootConstantBufferView(0, gpuFrame.constants->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(12, (reset ? frame.vertices : rrPreviousVertices.Get())->GetGPUVirtualAddress());
        commands->SetComputeRootDescriptorTable(13, guideTable);
        commands->Dispatch((cb.trace.width + 7) / 8, (cb.trace.height + 7) / 8, 1);

        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto shaderRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        for (unsigned i = 0; i < RrOutput; ++i) Transition(commands, gpuFrame.images[i].Get(), uav, shaderRead);
        UavBarrier(commands, gpuFrame[RrOutput]);

        NVSDK_NGX_D3D12_DLSSD_Eval_Params eval{};
        eval.pInColor = gpuFrame[RrColor];
        eval.pInDiffuseAlbedo = gpuFrame[RrDiffuse];
        eval.pInSpecularAlbedo = gpuFrame[RrSpecular];
        eval.pInNormals = gpuFrame[RrNormal];
        eval.pInDepth = gpuFrame[RrDepth];
        eval.pInMotionVectors = gpuFrame[RrMotion];
        eval.pInSpecularHitDistance = gpuFrame[RrHitDistance];
        eval.pInOutput = gpuFrame[RrOutput];
        // Moving the ray sample shifts the projected image in the opposite direction.
        eval.InJitterOffsetX = -cb.jitter.x;
        eval.InJitterOffsetY = -cb.jitter.y;
        eval.InRenderSubrectDimensions = {cb.trace.width, cb.trace.height};
        eval.InReset = reset;
        eval.InMVScaleX = eval.InMVScaleY = 1;
        XMFLOAT4X4 world, view, worldView, projection;
        std::memcpy(&world, scene.world, sizeof(world));
        std::memcpy(&view, scene.view, sizeof(view));
        const auto transform = XMMatrixMultiply(XMLoadFloat4x4(&world), XMLoadFloat4x4(&view));
        XMStoreFloat4x4(&worldView, transform);
        XMStoreFloat4x4(&projection, XMMatrixMultiply(XMMatrixInverse(nullptr, transform), XMLoadFloat4x4(&wvp)));
        eval.pInWorldToViewMatrix = &worldView._11;
        eval.pInViewToClipMatrix = &projection._11;
        rrStage = "evaluate NGX";
        const auto status = NGX_D3D12_EVALUATE_DLSSD_EXT(commands, rrFeature->handle, rrDevice->params, &eval);
        for (unsigned i = 0; i < RrOutput; ++i) Transition(commands, gpuFrame.images[i].Get(), shaderRead, uav);
        if (NVSDK_NGX_FAILED(status)) {
            rrStatus = uint32_t(status);
            rrFailureWidth = frame.width;
            rrFailureHeight = frame.height;
            return false;
        }

        const D3D12_RESOURCE_STATES pixelRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        Transition(commands, gpuFrame[RrOutput], uav, pixelRead);
        ID3D12DescriptorHeap* heaps[]{slot.textures.Get()};
        commands->SetDescriptorHeaps(1, heaps);
        commands->SetGraphicsRootSignature(rrCompositeRoot.Get());
        commands->SetPipelineState(rrCompositePso.Get());
        commands->SetGraphicsRoot32BitConstants(0, constantCount, &values, 0);
        commands->SetGraphicsRootDescriptorTable(1, {guideTable.ptr + SIZE_T(RrOutput) * descriptorStep});
        const D3D12_VIEWPORT output{0, 0, float(frame.width), float(frame.height), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(frame.width), LONG(frame.height)};
        commands->RSSetViewports(1, &output);
        commands->RSSetScissorRects(1, &rect);
        commands->OMSetRenderTargets(1, &frame.colorRtv, FALSE, nullptr);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, 1, 0, 0);
        Transition(commands, gpuFrame[RrOutput], pixelRead, uav);

        Transition(commands, frame.vertices, computeRead, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(commands, rrPreviousVertices.Get(), computeRead, D3D12_RESOURCE_STATE_COPY_DEST);
        commands->CopyBufferRegion(rrPreviousVertices.Get(), 0, frame.vertices, 0, bytes);
        Transition(commands, rrPreviousVertices.Get(), D3D12_RESOURCE_STATE_COPY_DEST, computeRead);
        Transition(commands, frame.vertices, D3D12_RESOURCE_STATE_COPY_SOURCE, computeRead);
        rrTopology = topology;
        rrPreviousWvp = wvp;
        ++rrSequence;
        if (rrRevision != viewport.sceneRevision || reset) rrStaticFrames = 0;
        rrRevision = viewport.sceneRevision;
        if (rrRevision && rrStaticFrames < accumulationLimit) ++rrStaticFrames;
        if (viewport.requestNextFrame && rrRevision && rrStaticFrames < accumulationLimit)
            *viewport.requestNextFrame = 1;
        activeDenoiser = RrQuality;
        rrWidth = cb.trace.width;
        rrHeight = cb.trace.height;
        return true;
    }
