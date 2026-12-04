    static constexpr D3D12_SO_DECLARATION_ENTRY kMeshCaptureSoEntry{
        0, "SV_Position", 0, 0, 4, 0
    };
    static constexpr UINT kMeshCaptureSoStride = 16;
    static constexpr D3D12_STREAM_OUTPUT_DESC kMeshCaptureSoDesc{
        &kMeshCaptureSoEntry, 1, &kMeshCaptureSoStride, 1, 0
    };

    struct MeshCaptureSoPage {
        ComPtr<ID3D12Resource> gpu;
        ComPtr<ID3D12Resource> readback;
        UINT64 capacity = 0;
        UINT64 used = 0;
    };

    struct MeshCaptureCounterPage {
        ComPtr<ID3D12Resource> gpu;
        ComPtr<ID3D12Resource> readback;
        UINT used = 0;
    };

    struct MeshCaptureSlice {
        size_t drawIndex = 0;
        size_t soPage = 0;
        UINT64 soOffset = 0;
        UINT64 soCapacity = 0;
        size_t counterPage = 0;
        UINT counterIndex = 0;
        uint64_t shaderTag = 0;
    };

    struct MeshCaptureFrame {
        bool active = false;
        std::vector<size_t> eligibleDraws;
        std::vector<size_t> stockDraws;
        std::vector<MeshCaptureSlice> pluginSlices;
    };

    static constexpr UINT kMeshCaptureCountersPerPage = 4096;
    static constexpr UINT64 kMeshCaptureDefaultPageBytes = 32ull * 1024ull * 1024ull;
    std::vector<MeshCaptureSoPage> meshCaptureSoPages;
    std::vector<MeshCaptureCounterPage> meshCaptureCounterPages;
    ComPtr<ID3D12Resource> meshCaptureCounterZeros;
    ComPtr<ID3D12Resource> meshCaptureSkinReadback;
    MeshCaptureFrame meshCaptureFrame;

    void BeginMeshCaptureFrame(ID3D12GraphicsCommandList* commands) {
        meshCaptureFrame = {};
        meshCaptureFrame.active = true;
        for (auto& page : meshCaptureSoPages) page.used = 0;
        if (!meshCaptureCounterZeros) {
            constexpr size_t bytes = size_t(kMeshCaptureCountersPerPage) * sizeof(UINT64);
            std::vector<UINT64> zeros(kMeshCaptureCountersPerPage, 0);
            Upload(meshCaptureCounterZeros, zeros.data(), bytes);
        }
        std::vector<D3D12_RESOURCE_BARRIER> toCopy, toStreamOut;
        toCopy.reserve(meshCaptureCounterPages.size());
        toStreamOut.reserve(meshCaptureCounterPages.size());
        for (auto& page : meshCaptureCounterPages) {
            if (!page.used) continue;
            toCopy.push_back(Barrier(page.gpu.Get(), D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_DEST));
            toStreamOut.push_back(Barrier(page.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT));
        }
        if (!toCopy.empty()) {
            commands->ResourceBarrier(static_cast<UINT>(toCopy.size()), toCopy.data());
            for (auto& page : meshCaptureCounterPages) {
                if (!page.used) continue;
                commands->CopyBufferRegion(page.gpu.Get(), 0, meshCaptureCounterZeros.Get(), 0,
                    UINT64(page.used) * sizeof(UINT64));
                page.used = 0;
            }
            commands->ResourceBarrier(static_cast<UINT>(toStreamOut.size()), toStreamOut.data());
        }
    }

    static std::string MeshCaptureObjectName(const Draw& draw) {
        return (draw.accessory ? "accessory_" : "model_") + std::to_string(draw.modelSlot);
    }

    bool MeshCaptureWantsDraw(MMDApp& app, const Draw& draw) const {
        if (!meshCapture.selectedOnly) return true;
        return !draw.accessory && app.ModelSlot(draw.modelSlot) == app.SelectedModel();
    }

    MeshCaptureSlice AllocateMeshCaptureSlice(ID3D12GraphicsCommandList* commands, size_t drawIndex,
                                              uint64_t shaderTag) {
        const auto& draw = draws[drawIndex];
        if (draw.count > 100000000u)
            throw std::runtime_error("DX12 mesh capture exceeded the maximum index count");
        const UINT64 baseBytes = UINT64(draw.count) * kMeshCaptureSoStride;
        const UINT64 capacity = (std::max)(UINT64(kMeshCaptureSoStride), baseBytes * 2ull);

        size_t soPageIndex = meshCaptureSoPages.size();
        for (size_t i = 0; i < meshCaptureSoPages.size(); ++i) {
            if (meshCaptureSoPages[i].capacity - meshCaptureSoPages[i].used >= capacity) {
                soPageIndex = i;
                break;
            }
        }
        if (soPageIndex == meshCaptureSoPages.size()) {
            MeshCaptureSoPage page;
            page.capacity = (std::max)(kMeshCaptureDefaultPageBytes, (capacity + 65535ull) & ~65535ull);
            Buffer(page.gpu, page.capacity, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_STREAM_OUT);
            Buffer(page.readback, page.capacity, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            meshCaptureSoPages.push_back(std::move(page));
        }
        auto& soPage = meshCaptureSoPages[soPageIndex];
        const UINT64 soOffset = soPage.used;
        soPage.used += capacity;

        size_t counterPageIndex = meshCaptureCounterPages.size();
        for (size_t i = 0; i < meshCaptureCounterPages.size(); ++i) {
            if (meshCaptureCounterPages[i].used < kMeshCaptureCountersPerPage) {
                counterPageIndex = i;
                break;
            }
        }
        if (counterPageIndex == meshCaptureCounterPages.size()) {
            constexpr UINT64 counterBytes = UINT64(kMeshCaptureCountersPerPage) * sizeof(UINT64);
            MeshCaptureCounterPage page;
            Buffer(page.gpu, counterBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
            Buffer(page.readback, counterBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            commands->CopyBufferRegion(page.gpu.Get(), 0, meshCaptureCounterZeros.Get(), 0, counterBytes);
            auto ready = Barrier(page.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
            commands->ResourceBarrier(1, &ready);
            meshCaptureCounterPages.push_back(std::move(page));
        }
        auto& counterPage = meshCaptureCounterPages[counterPageIndex];
        const UINT counterIndex = counterPage.used++;

        MeshCaptureSlice slice{drawIndex, soPageIndex, soOffset, capacity, counterPageIndex, counterIndex, shaderTag};
        meshCaptureFrame.pluginSlices.push_back(slice);
        return slice;
    }

    void BindMeshCaptureSlice(ID3D12GraphicsCommandList* commands, const MeshCaptureSlice& slice) const {
        const D3D12_STREAM_OUTPUT_BUFFER_VIEW view{
            meshCaptureSoPages[slice.soPage].gpu->GetGPUVirtualAddress() + slice.soOffset,
            slice.soCapacity,
            meshCaptureCounterPages[slice.counterPage].gpu->GetGPUVirtualAddress() +
                UINT64(slice.counterIndex) * sizeof(UINT64)
        };
        commands->SOSetTargets(0, 1, &view);
    }

    static void UnbindMeshCaptureSlice(ID3D12GraphicsCommandList* commands) {
        const D3D12_STREAM_OUTPUT_BUFFER_VIEW empty{};
        commands->SOSetTargets(0, 1, &empty);
    }

    void RecordMeshCaptureCopies(ID3D12GraphicsCommandList* commands, bool geometry, const gpu::Ticket& ticket) {
        if (!meshCaptureFrame.active) return;
        if (geometry && ticket.count) {
            const UINT64 skinBytes = UINT64(ticket.count) * sizeof(gpu::Output);
            Buffer(meshCaptureSkinReadback, skinBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            auto* source = skin.OutputResource(ticket);
            auto toCopy = Barrier(source, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            commands->ResourceBarrier(1, &toCopy);
            commands->CopyBufferRegion(meshCaptureSkinReadback.Get(), 0, source, 0, skinBytes);
            std::swap(toCopy.Transition.StateBefore, toCopy.Transition.StateAfter);
            commands->ResourceBarrier(1, &toCopy);
        }
        for (const auto& page : meshCaptureSoPages) {
            if (!page.used) continue;
            auto b = Barrier(page.gpu.Get(), D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
            commands->ResourceBarrier(1, &b);
            commands->CopyBufferRegion(page.readback.Get(), 0, page.gpu.Get(), 0, page.used);
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            commands->ResourceBarrier(1, &b);
        }
        for (const auto& page : meshCaptureCounterPages) {
            if (!page.used) continue;
            auto b = Barrier(page.gpu.Get(), D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
            commands->ResourceBarrier(1, &b);
            commands->CopyBufferRegion(page.readback.Get(), 0, page.gpu.Get(), 0, UINT64(page.used) * sizeof(UINT64));
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            commands->ResourceBarrier(1, &b);
        }
    }

    static std::array<float, 4> TransformClip(const float p[4], const d3dx::D3DXMATRIXF& matrix) {
        const auto* m = reinterpret_cast<const float*>(&matrix);
        std::array<float, 4> out{};
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                out[c] += p[r] * m[r * 4 + c];
        return out;
    }

    deformed_mesh_capture::Mesh BuildNativeCapturedMesh(const Draw& draw, const gpu::Output* skinVertices,
                                                        uint32_t skinVertexCount) const {
        deformed_mesh_capture::Mesh mesh;
        mesh.name = MeshCaptureObjectName(draw) + "_material_" + std::to_string(draw.materialIndex) + "_shader_0_pass_0";
        std::map<uint32_t, int32_t> remap;
        mesh.indices.reserve(draw.count);
        for (unsigned k = 0; k < draw.count; k += 3) {
            for (const unsigned corner : {0u, 2u, 1u}) {
                const uint32_t index = indices[draw.first + k + corner];
                if (index >= skinVertexCount || index < draw.vertexBase)
                    throw std::runtime_error("DX12 mesh capture index out of range");
                const auto inserted = remap.emplace(index, static_cast<int32_t>(remap.size()));
                if (inserted.second) {
                    const auto& v = skinVertices[index];
                    for (float c : v.position)
                        if (!std::isfinite(c)) throw std::runtime_error("DX12 native vertex position is not finite");
                    mesh.positions.push_back({v.position[0], v.position[1], -v.position[2]});
                    std::array<float, 3> normal{v.normal[0], v.normal[1], v.normal[2]};
                    const float length = std::hypot(normal[0], normal[1], normal[2]);
                    if (std::isfinite(length) && length > 1e-8f)
                        for (auto& c : normal) c /= length;
                    else
                        normal = {0.f, 0.f, 0.f};
                    normal[2] = -normal[2];
                    mesh.normals.push_back(normal);
                    mesh.uvs.push_back({v.uv[0], 1.f - v.uv[1]});
                    mesh.sourceVertices.push_back(index - draw.vertexBase);
                }
                mesh.indices.push_back(inserted.first->second);
            }
        }
        return mesh;
    }

    void FinalizeMeshCapture(bool geometry, const gpu::Ticket& ticket, const D3DMATRIX& unjitteredWvp) {
        meshCapture.nativeMeshes.clear();
        meshCapture.renderedMeshes.clear();
        meshCapture.error.clear();
        meshCapture.ready = false;
        if (!meshCaptureFrame.active) return;

        if (!geometry || !ticket.count || meshCaptureFrame.eligibleDraws.empty()) {
            meshCapture.ready = true;
            return;
        }

        d3dx::D3DXMATRIXF inverse{};
        auto& dx = d3dx::Get();
        dx.Load();
        if (!dx.inverse(&inverse, nullptr, reinterpret_cast<const d3dx::D3DXMATRIXF*>(&unjitteredWvp)))
            throw std::runtime_error("The DX12 export camera transform is singular");

        const UINT64 skinBytes = UINT64(ticket.count) * sizeof(gpu::Output);
        void* skinMapped = nullptr;
        D3D12_RANGE skinRange{0, static_cast<SIZE_T>(skinBytes)};
        Check12(meshCaptureSkinReadback->Map(0, &skinRange, &skinMapped), "map DX12 native mesh vertices");
        struct UnmapGuard {
            ID3D12Resource* resource = nullptr;
            ~UnmapGuard() {
                if (resource) {
                    const D3D12_RANGE noWrite{0, 0};
                    resource->Unmap(0, &noWrite);
                }
            }
        } skinGuard{meshCaptureSkinReadback.Get()};
        const auto* skinVertices = static_cast<const gpu::Output*>(skinMapped);

        std::map<size_t, size_t> nativeByDraw;
        meshCapture.nativeMeshes.reserve(meshCaptureFrame.eligibleDraws.size());
        for (const size_t drawIndex : meshCaptureFrame.eligibleDraws) {
            nativeByDraw.emplace(drawIndex, meshCapture.nativeMeshes.size());
            meshCapture.nativeMeshes.push_back(BuildNativeCapturedMesh(draws[drawIndex], skinVertices, ticket.count));
        }

        for (const size_t drawIndex : meshCaptureFrame.stockDraws) {
            const auto found = nativeByDraw.find(drawIndex);
            if (found != nativeByDraw.end())
                meshCapture.renderedMeshes.push_back(meshCapture.nativeMeshes[found->second]);
        }

        std::vector<const UINT64*> mappedCounters(meshCaptureCounterPages.size(), nullptr);
        std::vector<UnmapGuard> counterGuards(meshCaptureCounterPages.size());
        for (size_t i = 0; i < meshCaptureCounterPages.size(); ++i) {
            if (!meshCaptureCounterPages[i].used) continue;
            void* ptr = nullptr;
            D3D12_RANGE range{0, static_cast<SIZE_T>(UINT64(meshCaptureCounterPages[i].used) * sizeof(UINT64))};
            Check12(meshCaptureCounterPages[i].readback->Map(0, &range, &ptr), "map DX12 stream-output counters");
            mappedCounters[i] = static_cast<const UINT64*>(ptr);
            counterGuards[i].resource = meshCaptureCounterPages[i].readback.Get();
        }

        std::vector<const uint8_t*> mappedSo(meshCaptureSoPages.size(), nullptr);
        std::vector<UnmapGuard> soGuards(meshCaptureSoPages.size());
        for (size_t i = 0; i < meshCaptureSoPages.size(); ++i) {
            if (!meshCaptureSoPages[i].used) continue;
            void* ptr = nullptr;
            D3D12_RANGE range{0, static_cast<SIZE_T>(meshCaptureSoPages[i].used)};
            Check12(meshCaptureSoPages[i].readback->Map(0, &range, &ptr), "map DX12 stream-output vertices");
            mappedSo[i] = static_cast<const uint8_t*>(ptr);
            soGuards[i].resource = meshCaptureSoPages[i].readback.Get();
        }

        for (const auto& slice : meshCaptureFrame.pluginSlices) {
            const auto& draw = draws[slice.drawIndex];
            const UINT64 filledBytes = mappedCounters[slice.counterPage][slice.counterIndex];
            if (draw.count && filledBytes == 0)
                throw std::runtime_error("The active DX12 material plugin stripped stream output from its geometry pipeline");
            if (filledBytes == 0) continue;
            if (filledBytes > slice.soCapacity || (filledBytes == slice.soCapacity && filledBytes > UINT64(draw.count) * kMeshCaptureSoStride))
                throw std::runtime_error("The active DX12 geometry program exceeded the stream-output vertex capture limit");
            if (filledBytes % kMeshCaptureSoStride != 0)
                throw std::runtime_error("The active DX12 geometry program produced an unaligned vertex stream");
            const size_t emittedVertices = static_cast<size_t>(filledBytes / kMeshCaptureSoStride);
            if (emittedVertices % 3 != 0)
                throw std::runtime_error("The active DX12 geometry program produced an incomplete triangle stream");

            const auto* clipFloats = reinterpret_cast<const float*>(mappedSo[slice.soPage] + slice.soOffset);
            const auto readWorld = [&](size_t k) -> std::array<float, 3> {
                const auto p = TransformClip(clipFloats + k * 4, inverse);
                if (!std::isfinite(p[3]) || std::abs(p[3]) < 1e-10f)
                    throw std::runtime_error("The DX12 effect produced a vertex at infinity");
                std::array<float, 3> world{p[0] / p[3], p[1] / p[3], -p[2] / p[3]};
                for (float v : world)
                    if (!std::isfinite(v)) throw std::runtime_error("The DX12 effect produced a non-finite vertex");
                return world;
            };

            deformed_mesh_capture::Mesh mesh;
            const std::string prefix = MeshCaptureObjectName(draw) + "_material_" +
                std::to_string(draw.materialIndex) + "_shader_" + std::to_string(slice.shaderTag) + "_pass_";
            if (emittedVertices == draw.count) {
                std::map<uint32_t, int32_t> remap;
                mesh.indices.reserve(emittedVertices);
                for (size_t k = 0; k < emittedVertices; k += 3) {
                    for (const size_t corner : {size_t(0), size_t(2), size_t(1)}) {
                        const size_t emitted = k + corner;
                        const uint32_t index = indices[draw.first + emitted];
                        const auto world = readWorld(emitted);
                        const auto inserted = remap.emplace(index, static_cast<int32_t>(remap.size()));
                        if (inserted.second) {
                            mesh.positions.push_back(world);
                            mesh.sourceVertices.push_back(index - draw.vertexBase);
                            const auto& uv = skinVertices[index].uv;
                            mesh.uvs.push_back({uv[0], 1.f - uv[1]});
                        } else {
                            // If a shader emitted distinct positions for the same source vertex
                            // (e.g. via SV_PrimitiveID), split the vertex instead of collapsing it.
                            const auto& existing = mesh.positions[inserted.first->second];
                            const bool same =
                                std::abs(existing[0] - world[0]) <= 1e-5f &&
                                std::abs(existing[1] - world[1]) <= 1e-5f &&
                                std::abs(existing[2] - world[2]) <= 1e-5f;
                            if (!same) {
                                const auto splitIndex = static_cast<int32_t>(mesh.positions.size());
                                mesh.positions.push_back(world);
                                mesh.sourceVertices.push_back(UINT32_MAX);
                                const auto& uv = skinVertices[index].uv;
                                mesh.uvs.push_back({uv[0], 1.f - uv[1]});
                                mesh.indices.push_back(splitIndex);
                                continue;
                            }
                        }
                        mesh.indices.push_back(inserted.first->second);
                    }
                }
            } else {
                mesh.positions.reserve(emittedVertices);
                mesh.uvs.assign(emittedVertices, {0.f, 0.f});
                mesh.sourceVertices.assign(emittedVertices, UINT32_MAX);
                mesh.indices.reserve(emittedVertices);
                for (size_t k = 0; k < emittedVertices; k += 3) {
                    for (const size_t corner : {size_t(0), size_t(2), size_t(1)}) {
                        const auto idx = static_cast<int32_t>(mesh.positions.size());
                        mesh.positions.push_back(readWorld(k + corner));
                        mesh.indices.push_back(idx);
                    }
                }
            }

            unsigned ordinal = 0;
            bool duplicate = false;
            for (const auto& previous : meshCapture.renderedMeshes) {
                if (previous.name.rfind(prefix, 0) == 0) {
                    if (previous.indices == mesh.indices && previous.positions == mesh.positions &&
                        previous.uvs == mesh.uvs) {
                        duplicate = true;
                        break;
                    }
                    ++ordinal;
                }
            }
            if (!duplicate) {
                mesh.name = prefix + std::to_string(ordinal);
                meshCapture.renderedMeshes.push_back(std::move(mesh));
            }
        }
        meshCapture.ready = true;
    }
