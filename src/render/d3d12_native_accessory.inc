    AccessoryMesh& GetAccessoryMesh(unsigned slot, mdl::AccessoryRecord& accessory, IDirect3DDevice9* device) {
        auto* mesh = native_mesh::AccessoryMesh(&accessory);
        auto& cached = accessoryMeshes[slot];
        if (cached.source.Get() == mesh && cached.subsets.size() == accessory.materialCount) return cached;

        constexpr DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;
        AccessoryMesh result;
        result.source = static_cast<IUnknown*>(mesh);
        ComPtr<IUnknown> clone;
        using MeshNumber = DWORD (WINAPI*)(void*);
        if (d3dx::MeshMethod<MeshNumber, 6>(mesh)(mesh) != fvf) {
            void* normalized = nullptr;
            Check12(d3dx::CloneMeshFvf(mesh, 0x221, fvf, device, &normalized), "normalize native accessory vertex layout");
            clone.Attach(static_cast<IUnknown*>(normalized));
            mesh = normalized;
        }
        const auto vertexCount = d3dx::MeshMethod<MeshNumber, 5>(mesh)(mesh);
        const auto faceCount = d3dx::MeshMethod<MeshNumber, 4>(mesh)(mesh);
        constexpr size_t stride = 8 * sizeof(float);
        if (d3dx::MeshMethod<MeshNumber, 8>(mesh)(mesh) != stride ||
            vertexCount > UINT_MAX / sizeof(gpu::Vertex) || faceCount > UINT_MAX / (3 * sizeof(uint32_t)))
            throw std::runtime_error("unsupported native accessory mesh size or layout");
        result.vertices.resize(vertexCount);
        result.subsets.resize(accessory.materialCount);
        std::vector<uint32_t> meshIndices(size_t(faceCount) * 3);
        std::vector<DWORD> attributes(faceCount);
        ComPtr<IDirect3DVertexBuffer9> vertices;
        ComPtr<IDirect3DIndexBuffer9> indexBuffer;
        Check12(d3dx::MeshVertexBuffer(mesh, &vertices), "read native accessory vertices");
        Check12(d3dx::MeshIndexBuffer(mesh, &indexBuffer), "read native accessory indices");
        D3DINDEXBUFFER_DESC indexDesc{};
        Check12(indexBuffer->GetDesc(&indexDesc), "read native accessory index format");
        const bool wide = indexDesc.Format == D3DFMT_INDEX32;
        if (!wide && indexDesc.Format != D3DFMT_INDEX16) throw std::runtime_error("unsupported native accessory index format");
        void* bytes = nullptr;
        Check12(vertices->Lock(0, 0, &bytes, D3DLOCK_READONLY), "lock native accessory vertices");
        for (unsigned i = 0; i < vertexCount; ++i) {
            auto& v = result.vertices[i];
            const auto* src = static_cast<const unsigned char*>(bytes) + size_t(i) * stride;
            std::memcpy(v.position, src, sizeof(v.position));
            std::memcpy(v.normal, src + 3 * sizeof(float), sizeof(v.normal));
            std::memcpy(v.uv, src + 6 * sizeof(float), sizeof(v.uv));
            v.bones[1] = v.bones[2] = v.bones[3] = -1;
            v.weights[0] = 1.f;
        }
        Check12(vertices->Unlock(), "unlock native accessory vertices");
        Check12(indexBuffer->Lock(0, 0, &bytes, D3DLOCK_READONLY), "lock native accessory indices");
        if (wide) std::copy_n(static_cast<const uint32_t*>(bytes), meshIndices.size(), meshIndices.begin());
        else std::copy_n(static_cast<const uint16_t*>(bytes), meshIndices.size(), meshIndices.begin());
        Check12(indexBuffer->Unlock(), "unlock native accessory indices");

        DWORD* materialIds = nullptr;
        using LockAttributes = HRESULT (WINAPI*)(void*, DWORD, DWORD**);
        using UnlockAttributes = HRESULT (WINAPI*)(void*);
        Check12(d3dx::MeshMethod<LockAttributes, 24>(mesh)(mesh, D3DLOCK_READONLY, &materialIds),
            "lock native accessory attributes");
        if (faceCount) std::copy_n(materialIds, faceCount, attributes.begin());
        Check12(d3dx::MeshMethod<UnlockAttributes, 25>(mesh)(mesh), "unlock native accessory attributes");
        for (unsigned face = 0; face < faceCount; ++face) {
            if (attributes[face] >= result.subsets.size()) throw std::runtime_error("invalid native accessory material");
            auto& subset = result.subsets[attributes[face]];
            for (unsigned point = 0; point < 3; ++point) {
                const auto index = meshIndices[size_t(face) * 3 + point];
                if (index >= vertexCount) throw std::runtime_error("invalid native accessory index");
                subset.push_back(index);
            }
        }
        cached = std::move(result);
        return cached;
    }

    const AccessoryReplay* PrepareAccessoryReplay(MMDApp& app, mdl::AccessoryRecord& accessory,
        unsigned slot, const AccessoryMesh& source, double seconds) {
        AccessoryReplay next;
        bool local = false;
        if (!mesh_bake_cache::DescribeNativeMeshPlayback(&accessory, seconds, next.binding, next.samples, &local)) {
            if (accessoryReplays.erase(slot)) aaSamples = 0;
            return nullptr;
        }
        if (!local) EffectAccessoryWorldMatrix(app, accessory, next.world.data());
        const auto previous = accessoryReplays.find(slot);
        const bool sameBinding = previous != accessoryReplays.end() && previous->second.binding == next.binding &&
            previous->second.mesh.source.Get() == source.source.Get();
        if (sameBinding && previous->second.samples == next.samples && previous->second.world == next.world)
            return &previous->second;

        mesh_data::Mesh mesh;
        mesh.vertices.resize(source.vertices.size());
        mesh.materials.resize(source.subsets.size());
        for (std::size_t i = 0; i < source.vertices.size(); ++i) {
            const auto& from = source.vertices[i];
            auto& to = mesh.vertices[i];
            std::copy_n(from.position, 3, to.position);
            std::copy_n(from.normal, 3, to.normal);
            std::copy_n(from.uv, 2, to.uv);
        }
        for (uint32_t material = 0; material < source.subsets.size(); ++material) {
            const auto& subset = source.subsets[material];
            for (std::size_t i = 0; i < subset.size(); i += 3)
                mesh.triangles.push_back({{subset[i], subset[i + 1], subset[i + 2]}, material});
        }
        native_mesh::ReplayAccessoryMesh(&accessory, seconds, next.world.data(), mesh);
        if (mesh.vertices.size() > UINT_MAX / sizeof(gpu::Vertex) ||
            mesh.triangles.size() > UINT_MAX / (3 * sizeof(uint32_t)))
            throw std::runtime_error("Unsupported cached accessory mesh size");
        next.mesh.source = source.source;
        next.mesh.vertices.resize(mesh.vertices.size());
        next.mesh.subsets.resize(mesh.materials.size());
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            const auto& from = mesh.vertices[i];
            auto& to = next.mesh.vertices[i];
            std::copy_n(from.position, 3, to.position);
            std::copy_n(from.normal, 3, to.normal);
            std::copy_n(from.uv, 2, to.uv);
            to.bones[1] = to.bones[2] = to.bones[3] = -1;
            to.weights[0] = 1.f;
        }
        for (const auto& triangle : mesh.triangles) {
            auto& indices = next.mesh.subsets[triangle.material];
            indices.insert(indices.end(), std::begin(triangle.vertex), std::end(triangle.vertex));
        }
        if (!sameBinding || previous->second.mesh.subsets != next.mesh.subsets) aaSamples = 0;
        next.revision = ++accessoryReplayRevision;
        return &accessoryReplays.insert_or_assign(slot, std::move(next)).first->second;
    }

    void GatherAccessory(MMDApp& app, mdl::AccessoryRecord& accessory, unsigned slot,
                         unsigned& vertexBase, bool rebuild, Frame& frame, unsigned frameSlot, bool carrierOnly,
                         bool modelEffectFrame, bool capturedEffectGeometry) {
        const auto replay = accessoryReplays.find(slot);
        const auto& mesh = replay != accessoryReplays.end() ? replay->second.mesh : accessoryMeshes.at(slot);
        const auto base = vertexBase;
        const auto bone = static_cast<int>(packed.bones.size());
        const auto material = static_cast<unsigned>(packed.materials.size());
        auto& transform = packed.bones.emplace_back();
        EffectAccessoryWorldMatrix(app, accessory, transform.matrix);
        transform.quaternion[3] = transform.qdefRotation[3] = 1.f;
        packed.materials.emplace_back();
        if (rebuild) for (auto v : mesh.vertices) {
            v.bones[0] = bone;
            v.material = material;
            packed.vertices.push_back(v);
        }
        const auto vertexCount = static_cast<unsigned>(mesh.vertices.size());
        vertexBase += vertexCount;
        hasShadowGeometry |= vertexCount && !carrierOnly;

        const auto* materials = static_cast<const D3DMATERIAL9*>(accessory.materials);
        for (unsigned i = 0; i < mesh.subsets.size(); ++i) {
            const auto& subset = mesh.subsets[i];
            if (subset.empty()) continue;
            if (draws.size() >= 10000) throw std::runtime_error("Native material capacity exceeded");
            Draw draw{};
            draw.first = static_cast<unsigned>(indices.size());
            draw.count = static_cast<unsigned>(subset.size());
            for (auto index : subset) indices.push_back(base + index);
            draw.textureSlot = frameSlot * 30000 + static_cast<unsigned>(draws.size()) * 3;
            draw.accessory = true;
            draw.capturedEffectGeometry = capturedEffectGeometry;
            draw.mmeShaderMaterial = modelEffectFrame && accessory.shadowEnabled;
            draw.carrierOnly = carrierOnly;
            draw.accessoryOrder = accessory.order;
            draw.modelSlot = slot;
            draw.materialIndex = i;
            draw.vertexBase = base;
            draw.counts = {static_cast<int32_t>(vertexCount), static_cast<int32_t>(mesh.subsets.size())};
            const bool sourceMaterial = i < accessory.materialCount;
            D3DMATERIAL9 mat{};
            if (sourceMaterial) mat = materials[i];
            else mat.Diffuse = {1.f, 1.f, 1.f, 1.f};
            draw.fxMaterial = mat;
            draw.fxMaterial.Diffuse.r *= 10.f;
            draw.fxMaterial.Diffuse.g *= 10.f;
            draw.fxMaterial.Diffuse.b *= 10.f;
            if (!modelEffectFrame || !accessory.shadowEnabled) draw.fxMaterial.Diffuse.a *= accessory.opacity;
            std::copy_n(&mat.Diffuse.r, 4, draw.materialAmbient);
            draw.materialAmbient[3] *= accessory.opacity;
            std::copy_n(&mat.Emissive.r, 3, draw.emissive);
            std::copy_n(&mat.Ambient.r, 4, draw.fxAmbient);
            std::copy_n(&mat.Emissive.r, 4, draw.fxEmissive);
            std::copy_n(&mat.Specular.r, 3, draw.specular);
            draw.specular[3] = mat.Power;
            std::fill_n(draw.toonColor, 3, 1.f);
            std::fill_n(draw.fxToonColor, 4, 1.f);
            const auto maps = sourceMaterial ? AccessoryMaps(app, accessory, i) : decltype(AccessoryMaps(app, accessory, i)){};
            draw.diffuseAlpha = maps.diffuseAlpha;
            draw.sphereMode = maps.sphereMode;
            draw.diffuseTexture = Descriptor(maps.diffuse, frame, draw.textureSlot);
            if (maps.screen) {
                accessoryUsesScreen = true;
                if (accessoryScreen) {
                    draw.diffuseTexture = accessoryScreen.Get();
                    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
                    view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    view.Texture2D.MipLevels = 1;
                    auto handle = srvs->GetCPUDescriptorHandleForHeapStart();
                    handle.ptr += size_t(draw.textureSlot) * srvStep;
                    Device()->CreateShaderResourceView(accessoryScreen.Get(), &view, handle);
                    Check12(Frame::Retain(&frame, accessoryScreen.Get()), "retain native accessory screen texture");
                }
            }
            draw.sphereTexture = Descriptor(maps.sphere, frame, draw.textureSlot + 1);
            Descriptor(nullptr, frame, draw.textureSlot + 2);
            draw.additive = accessory.additiveBlend != 0;
            draw.alpha = draw.diffuseAlpha || draw.materialAmbient[3] < 1 || draw.additive;
            draw.castsGroundShadow = draw.castsShadow = draw.receivesShadow = accessory.shadowEnabled != 0;
            draw.zplotCaster = draw.castsShadow && !accessory.additiveBlend && mat.Diffuse.a != .98f;
            draws.push_back(draw);
        }
    }

    void CaptureAccessoryScreen(ID3D12GraphicsCommandList* commands, ID3D12Resource* source) {
        if (!accessoryScreen) {
            auto desc = source->GetDesc();
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            Check12(Device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                nullptr, IID_PPV_ARGS(&accessoryScreen)),
                "allocate native accessory screen texture");
        }
        D3D12_RESOURCE_BARRIER barriers[]{
            Barrier(source, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
            Barrier(accessoryScreen.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
        commands->ResourceBarrier(2, barriers);
        commands->CopyResource(accessoryScreen.Get(), source);
        for (auto& barrier : barriers) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        commands->ResourceBarrier(2, barriers);
    }
