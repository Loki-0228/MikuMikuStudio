    static bool OwnsScriptResource(ID3D12Device* device, ID3D12DeviceChild* child) noexcept {
        ComPtr<ID3D12Device> owner;
        return child && SUCCEEDED(child->GetDevice(IID_PPV_ARGS(&owner))) && owner.Get() == device;
    }

    static bool CompatibleScriptColorView(ID3D12Device* device, DXGI_FORMAT storage, DXGI_FORMAT view) noexcept {
        DXGI_FORMAT linear;
        switch (storage) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: linear = DXGI_FORMAT_R8G8B8A8_UNORM; break;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: linear = DXGI_FORMAT_B8G8R8A8_UNORM; break;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS: linear = DXGI_FORMAT_B8G8R8X8_UNORM; break;
        case DXGI_FORMAT_BC1_TYPELESS: linear = DXGI_FORMAT_BC1_UNORM; break;
        case DXGI_FORMAT_BC2_TYPELESS: linear = DXGI_FORMAT_BC2_UNORM; break;
        case DXGI_FORMAT_BC3_TYPELESS: linear = DXGI_FORMAT_BC3_UNORM; break;
        case DXGI_FORMAT_BC7_TYPELESS: linear = DXGI_FORMAT_BC7_UNORM; break;
        default:
            return storage != DXGI_FORMAT_UNKNOWN && (view == storage ||
                (view == mms::dx12::SrgbViewFormat(storage) && mms::dx12::SupportsSrgbViewCast(device)));
        }
        // A typeless color resource may expose either typed view on all devices.
        return view == linear || view == mms::dx12::SrgbViewFormat(linear);
    }

    static bool ValidateScriptSurface(ID3D12Device* device, const MmsDx12GeometrySurfaceV1& surface,
                                      const MmsDx12GeometrySurfaceV1& base, bool depth) {
        if (!surface.view.ptr || !surface.width || !surface.height || !surface.samples.Count) return false;
        if (!surface.resource) return !surface.heap && surface.view.ptr == base.view.ptr &&
            surface.width == base.width && surface.height == base.height && surface.format == base.format &&
            surface.samples.Count == base.samples.Count && surface.samples.Quality == base.samples.Quality;
        if (!OwnsScriptResource(device, surface.resource) || !OwnsScriptResource(device, surface.heap)) return false;
        const auto heap = surface.heap->GetDesc();
        const auto type = depth ? D3D12_DESCRIPTOR_HEAP_TYPE_DSV : D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (heap.Type != type) return false;
        const auto start = surface.heap->GetCPUDescriptorHandleForHeapStart().ptr;
        const auto stride = device->GetDescriptorHandleIncrementSize(type);
        if (surface.view.ptr < start || (surface.view.ptr - start) % stride ||
            (surface.view.ptr - start) / stride >= heap.NumDescriptors) return false;
        const auto desc = surface.resource->GetDesc();
        const bool compatibleFormat = depth
            ? desc.Format == surface.format || desc.Format == mms::dx12::GetDepthFormats(surface.format).resource
            : CompatibleScriptColorView(device, desc.Format, surface.format);
        UINT face = 0;
        const bool cube = !depth && mms::dx12::IsCubeTexture(desc) &&
            mms::dx12::CubeColorFace(device, surface.heap, surface.view, face);
        const bool flat = desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
            desc.DepthOrArraySize == 1 && (!depth || desc.MipLevels == 1);
        return (flat || cube) && compatibleFormat &&
            desc.Width == surface.width &&
            desc.Height == surface.height && desc.SampleDesc.Count == surface.samples.Count &&
            desc.SampleDesc.Quality == surface.samples.Quality &&
            (desc.Flags & (depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET));
    }

    static UINT ScriptColorSubresource(ID3D12Device* device, const MmsDx12GeometrySurfaceV1& color) {
        return mms::dx12::ColorSubresource(device, color.resource, color.heap, color.view);
    }

    static bool SameScriptColor(ID3D12Device* device, const MmsDx12GeometrySurfaceV1& a,
                                const MmsDx12GeometrySurfaceV1& b) {
        return a.resource && a.resource == b.resource &&
            ScriptColorSubresource(device, a) == ScriptColorSubresource(device, b);
    }

    static D3D12_SRV_DIMENSION ScriptTextureDimension(const D3D12_RESOURCE_DESC& desc) {
        if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D) return D3D12_SRV_DIMENSION_TEXTURE3D;
        if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D) {
            if (desc.DepthOrArraySize == 1) return D3D12_SRV_DIMENSION_TEXTURE2D;
            if (desc.DepthOrArraySize == 6 && desc.Width == desc.Height) return D3D12_SRV_DIMENSION_TEXTURECUBE;
        }
        return D3D12_SRV_DIMENSION_UNKNOWN;
    }

    static bool ValidateScriptCommand(ID3D12Device* device, const MmsDx12GeometryScriptV1& script,
                                      const MmsDx12GeometryCommandV1& command, const ScriptInputs& inputs) {
        const auto op = command.op & MMS_DX12_GEOMETRY_SCRIPT_OP_MASK;
        const auto autoMips = (command.op & MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK) >>
            MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT;
        const bool buffer = op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER ||
            op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER_BLEND_FACTOR;
        const bool blendFactor = op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BLEND_FACTOR ||
            op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER_BLEND_FACTOR;
        const bool draw = blendFactor || buffer || op == MMS_DX12_GEOMETRY_SCRIPT_DRAW;
        constexpr auto flags = MMS_DX12_GEOMETRY_SCRIPT_OP_MASK | MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK |
            MMS_DX12_GEOMETRY_SCRIPT_LEGACY_PIXEL_CENTER;
        if (!command.colorCount || command.colorCount > 4 ||
            (command.op & ~flags) || (!draw && (command.op & MMS_DX12_GEOMETRY_SCRIPT_LEGACY_PIXEL_CENTER)) ||
            op > MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE || (autoMips >> command.colorCount) ||
            (autoMips && (op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH || op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE)))
            return false;
        if (blendFactor && !std::all_of(std::begin(command.color), std::end(command.color),
                [](float value) { return value >= 0.f && value <= 1.f; })) return false;
        const auto& first = command.colors[0];
        for (unsigned i = 0; i < command.colorCount; ++i) {
            const auto& color = command.colors[i];
            if (autoMips & (1u << i)) {
                if (!OwnsScriptResource(device, color.resource) ||
                    std::any_of(std::begin(script.colors), std::end(script.colors),
                        [&](const auto& bound) { return bound.resource == color.resource; })) return false;
                const auto desc = color.resource->GetDesc();
                if (desc.DepthOrArraySize != 1 || desc.MipLevels <= 1 ||
                    (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
                    !mms::dx12::SupportsColorMipmaps(device, desc.Format)) return false;
            }
            if (i != 0 && !color.view.ptr) {
                if (color.resource || color.heap) return false;
                continue;
            }
            if (!ValidateScriptSurface(device, color, script.colors[i], false)) return false;
            for (unsigned j = 0; j < i; ++j)
                if (color.view.ptr == command.colors[j].view.ptr ||
                    SameScriptColor(device, color, command.colors[j])) return false;
            if (draw &&
                (color.width != first.width || color.height != first.height || color.samples.Count != first.samples.Count ||
                 color.samples.Quality != first.samples.Quality)) return false;
        }
        if (command.depth.view.ptr && !ValidateScriptSurface(device, command.depth, script.depth, true))
            return false;
        if (op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE) {
            auto* value = inputs[0].resource;
            if (command.pipeline || !OwnsScriptResource(device, value) || inputs[0].format != DXGI_FORMAT_R32_FLOAT ||
                std::any_of(inputs.begin() + 1, inputs.end(), [](const auto& input) { return input.resource; }))
                return false;
            const auto desc = value->GetDesc();
            return desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && desc.Width >= sizeof(float);
        }
        if (op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH)
            return command.clearDepth >= 0.f && command.clearDepth <= 1.f;
        if (!draw) return true;
        if (command.stencilRef > 255 || !OwnsScriptResource(device, command.pipeline)) return false;
        if (command.depth.view.ptr &&
            (command.depth.width < first.width || command.depth.height < first.height ||
             command.depth.samples.Count != first.samples.Count || command.depth.samples.Quality != first.samples.Quality))
            return false;
        for (const auto& input : inputs) {
            if (!input.resource) continue;
            if (!OwnsScriptResource(device, input.resource)) return false;
            const auto desc = input.resource->GetDesc();
            const bool depthInput = (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0;
            const auto depthFormats = mms::dx12::GetDepthFormats(desc.Format);
            const auto format = depthInput ? depthFormats.srv : desc.Format;
            const bool compatibleFormat = depthInput ? format == input.format :
                CompatibleScriptColorView(device, format, input.format);
            const auto dimension = ScriptTextureDimension(desc);
            if (dimension == D3D12_SRV_DIMENSION_UNKNOWN ||
                desc.SampleDesc.Count != 1 || format == DXGI_FORMAT_UNKNOWN || !compatibleFormat ||
                (depthInput && (dimension != D3D12_SRV_DIMENSION_TEXTURE2D ||
                    desc.MipLevels != 1 || desc.Format != depthFormats.resource)) ||
                (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)) return false;
            for (unsigned i = 0; i < command.colorCount; ++i)
                if (input.resource == command.colors[i].resource) return false;
            if (input.resource == command.depth.resource) return false;
        }
        return true;
    }

    static void SetScriptViewport(ID3D12GraphicsCommandList* commands, unsigned width, unsigned height,
                                  float origin = 0.f) {
        const D3D12_VIEWPORT viewport{origin, origin, float(width), float(height), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(width), LONG(height)};
        commands->RSSetViewports(1, &viewport);
        commands->RSSetScissorRects(1, &rect);
    }

    static bool SameScriptInputs(const ScriptInputs& a, const ScriptInputs& b) {
        return std::equal(a.begin(), a.end(), b.begin(), [](const auto& a, const auto& b) {
            return a.resource == b.resource && a.format == b.format && a.componentMapping == b.componentMapping;
        });
    }

    D3D12_GPU_DESCRIPTOR_HANDLE ScriptInputTable(Frame& frame, unsigned slot, const ScriptInputs& inputs) {
        const auto match = [&](const ScriptInputs& group) { return SameScriptInputs(group, inputs); };
        const auto found = std::find_if(frame.scriptInputs.begin(), frame.scriptInputs.end(), match);
        const unsigned group = static_cast<unsigned>(found - frame.scriptInputs.begin());
        const auto offset = group * static_cast<unsigned>(std::size(inputs));
        if (offset + inputs.size() > ScriptDescriptorsPerFrame - frame.scriptMipDescriptors)
            throw std::runtime_error("native object FX descriptor capacity exceeded");
        const auto index = ScriptDescriptorStart + slot * ScriptDescriptorsPerFrame + offset;
        if (found == frame.scriptInputs.end()) {
            frame.scriptInputs.push_back(inputs);
            auto cpu = srvs->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr += size_t(index) * srvStep;
            for (const auto& input : inputs) {
                D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                srv.Format = input.resource ? input.format : DXGI_FORMAT_R8G8B8A8_UNORM;
                srv.Shader4ComponentMapping = input.componentMapping ? input.componentMapping :
                    D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                const auto desc = input.resource ? input.resource->GetDesc() : D3D12_RESOURCE_DESC{};
                srv.ViewDimension = input.resource ? ScriptTextureDimension(desc) : D3D12_SRV_DIMENSION_TEXTURE2D;
                const UINT mips = input.resource ? desc.MipLevels : 1;
                if (srv.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE3D) srv.Texture3D.MipLevels = mips;
                else if (srv.ViewDimension == D3D12_SRV_DIMENSION_TEXTURECUBE) srv.TextureCube.MipLevels = mips;
                else srv.Texture2D.MipLevels = mips;
                if (input.resource) Check12(Frame::Retain(&frame, input.resource), "retain native script input");
                Device()->CreateShaderResourceView(input.resource, &srv, cpu);
                cpu.ptr += srvStep;
            }
        }
        auto gpu = srvs->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += UINT64(index) * srvStep;
        return gpu;
    }

    static bool ValidScriptSampler(const D3D12_SAMPLER_DESC& state, bool anisoPointMip) {
        const auto address = [](D3D12_TEXTURE_ADDRESS_MODE mode) {
            return mode >= D3D12_TEXTURE_ADDRESS_MODE_WRAP && mode <= D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
        };
        return ScriptFilterSupported(state.Filter, anisoPointMip) &&
            address(state.AddressU) && address(state.AddressV) && address(state.AddressW) &&
            state.MaxAnisotropy >= 1 && state.MaxAnisotropy <= 16 &&
            std::isfinite(state.MipLODBias) && std::isfinite(state.MinLOD) && std::isfinite(state.MaxLOD) &&
            state.MinLOD <= state.MaxLOD && state.ComparisonFunc == D3D12_COMPARISON_FUNC_ALWAYS &&
            std::all_of(std::begin(state.BorderColor), std::end(state.BorderColor), [](float value) { return std::isfinite(value); });
    }

    void SetGeometryHeaps(Frame& frame, ID3D12GraphicsCommandList* commands, ID3D12DescriptorHeap* textureHeap = nullptr) {
        if (!frame.scriptSamplerHeap) {
            const D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
                D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
            Check12(Device()->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&frame.scriptSamplerHeap)), "native script sampler heap");
            frame.scriptSamplerHeap->SetName(L"MMS native geometry sampler heap");
        }
        ID3D12DescriptorHeap* heaps[]{textureHeap ? textureHeap : srvs.Get(), frame.scriptSamplerHeap.Get()};
        commands->SetDescriptorHeaps(2, heaps);
    }

    ScriptSamplers ResolveScriptSamplers(const ScriptBindings* bindings, unsigned stage) const {
        auto states = defaultSamplers;
        if (bindings) for (unsigned s = 0; s < states.size(); ++s)
            if (bindings->samplerMasks[stage] & (1u << s)) states[s] = bindings->samplers[stage][s];
        return states;
    }

    bool ScriptDescriptorsFit(const Frame& frame, const MmsDx12GeometryCommandV1* ops,
                              const std::vector<ScriptBindings>& bindings) const {
        const auto descriptorsUsed = frame.scriptInputs.size() * MMS_DX12_GEOMETRY_EXTENDED_INPUTS + frame.scriptMipDescriptors;
        constexpr size_t samplerGroups = D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE / MMS_DX12_GEOMETRY_SAMPLERS;
        const auto count = bindings.size();
        if (count == 0 || (descriptorsUsed + count * (MMS_DX12_GEOMETRY_EXTENDED_INPUTS + 4 * D3D12_REQ_MIP_LEVELS) <=
                ScriptDescriptorsPerFrame && frame.scriptSamplers.size() + 1 + 2 * count <= samplerGroups)) return true;
        auto used = descriptorsUsed;
        std::vector<const ScriptInputs*> newInputs;
        std::vector<ScriptSamplers> newSamplers;
        std::vector<ID3D12Resource*> newMips;
        for (size_t i = 0; i < count; ++i) {
            const auto& op = ops[i];
            if (op.pipeline) {
                const auto& binding = bindings[i];
                const auto same = [&](const ScriptInputs& other) { return SameScriptInputs(other, binding.inputs); };
                if (std::none_of(frame.scriptInputs.begin(), frame.scriptInputs.end(), same) &&
                    std::none_of(newInputs.begin(), newInputs.end(), [&](const auto* other) { return same(*other); })) {
                    newInputs.push_back(&binding.inputs);
                    used += MMS_DX12_GEOMETRY_EXTENDED_INPUTS;
                }
                if (frame.scriptSamplers.empty() && newSamplers.empty()) newSamplers.push_back(defaultSamplers);
                for (unsigned stage = 0; stage < 2; ++stage) {
                    if (!binding.samplerMasks[stage]) continue;
                    const auto states = ResolveScriptSamplers(&binding, stage);
                    const auto match = [&](const ScriptSamplers& other) {
                        return std::memcmp(states.data(), other.data(), sizeof(states)) == 0;
                    };
                    if (std::none_of(frame.scriptSamplers.begin(), frame.scriptSamplers.end(), match) &&
                        std::none_of(newSamplers.begin(), newSamplers.end(), match)) newSamplers.push_back(states);
                }
                if (frame.scriptSamplers.size() + newSamplers.size() > samplerGroups) return false;
            }
            const auto autoMips = (op.op & MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK) >> MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT;
            for (unsigned slot = 0; slot < op.colorCount; ++slot) {
                if (!(autoMips & (1u << slot))) continue;
                auto* resource = op.colors[slot].resource;
                if (frame.scriptMipViews.count(resource) || std::find(newMips.begin(), newMips.end(), resource) != newMips.end()) continue;
                newMips.push_back(resource);
                used += resource->GetDesc().MipLevels - 1;
            }
            if (used > ScriptDescriptorsPerFrame) return false;
        }
        return true;
    }

    void BindScriptSamplers(Frame& frame, ID3D12GraphicsCommandList* commands, unsigned stage,
                            ScriptBindings* bindings = nullptr) {
        if (bindings && bindings->samplerTables[stage].ptr) {
            commands->SetGraphicsRootDescriptorTable(12 + stage, bindings->samplerTables[stage]);
            return;
        }
        const auto mask = bindings ? bindings->samplerMasks[stage] : 0u;
        if (!mask && !frame.scriptSamplers.empty()) {
            const auto gpu = frame.scriptSamplerHeap->GetGPUDescriptorHandleForHeapStart();
            if (bindings) bindings->samplerTables[stage] = gpu;
            commands->SetGraphicsRootDescriptorTable(12 + stage, gpu);
            return;
        }
        const auto states = ResolveScriptSamplers(bindings, stage);
        if (mask && frame.scriptSamplers.empty()) BindScriptSamplers(frame, commands, stage);
        const auto match = [&](const ScriptSamplers& existing) {
            return std::memcmp(existing.data(), states.data(), sizeof(states)) == 0;
        };
        const auto found = std::find_if(frame.scriptSamplers.begin(), frame.scriptSamplers.end(), match);
        const auto group = static_cast<unsigned>(found - frame.scriptSamplers.begin());
        const auto offset = group * MMS_DX12_GEOMETRY_SAMPLERS;
        if (found == frame.scriptSamplers.end()) {
            if (offset >= D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE)
                throw std::runtime_error("native object FX sampler capacity exceeded");
            frame.scriptSamplers.push_back(states);
            auto cpu = frame.scriptSamplerHeap->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr += size_t(offset) * samplerStep;
            for (const auto& state : states) {
                Device()->CreateSampler(&state, cpu);
                cpu.ptr += samplerStep;
            }
        }
        auto gpu = frame.scriptSamplerHeap->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += UINT64(offset) * samplerStep;
        if (bindings) bindings->samplerTables[stage] = gpu;
        commands->SetGraphicsRootDescriptorTable(12 + stage, gpu);
    }

    ID3D12GraphicsCommandList* AssetCommands(Frame& frame) {
        if (!frame.assetListOpen) {
            if (!frame.assetAllocator) {
                Check12(Device()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                    IID_PPV_ARGS(&frame.assetAllocator)), "native FX asset upload allocator");
            } else Check12(frame.assetAllocator->Reset(), "reset native FX asset upload allocator");
            if (!frame.assetList) {
                Check12(Device()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                    frame.assetAllocator.Get(), nullptr, IID_PPV_ARGS(&frame.assetList)), "native FX asset upload list");
            } else Check12(frame.assetList->Reset(frame.assetAllocator.Get(), nullptr), "reset native FX asset upload list");
            frame.assetListOpen = true;
        }
        return frame.assetList.Get();
    }

    MmsResult BorrowAssetCommands(Frame& frame, MmsDx12GeometryAssetCommandsV1* out) noexcept {
        try {
            *out = {AssetCommands(frame), &frame, Frame::Retain, frame.renderSerial};
            auto& readback = plugins::Dx12ReadbackHost::Get();
            readback.RegisterList(Device(), generation, frame.renderSerial, out->commands, frame.assetAllocator.Get());
            readback.GrantBorrowed(out->commands);
            return MMS_OK;
        } catch (...) { return MMS_E_FAILED; }
    }

    MmsResult RecordScriptTextureUpload(Frame& frame, ID3D12Resource* destination, ID3D12Resource* upload) {
        if (!OwnsScriptResource(Device(), destination) || !OwnsScriptResource(Device(), upload)) return MMS_E_ARGUMENT;
        const auto texture = destination->GetDesc();
        const auto source = upload->GetDesc();
        const auto dimension = ScriptTextureDimension(texture);
        if (dimension == D3D12_SRV_DIMENSION_UNKNOWN ||
            texture.SampleDesc.Count != 1 || !texture.MipLevels || texture.MipLevels > D3D12_REQ_MIP_LEVELS ||
            texture.Flags != D3D12_RESOURCE_FLAG_NONE || source.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
            return MMS_E_ARGUMENT;
        D3D12_HEAP_PROPERTIES properties{};
        if (FAILED(upload->GetHeapProperties(&properties, nullptr)) || properties.Type != D3D12_HEAP_TYPE_UPLOAD)
            return MMS_E_ARGUMENT;
        D3D12_FEATURE_DATA_FORMAT_INFO plane{texture.Format};
        if (FAILED(Device()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_INFO, &plane, sizeof(plane))) ||
            plane.PlaneCount != 1) return MMS_E_ARGUMENT;
        const unsigned subresources = dimension == D3D12_SRV_DIMENSION_TEXTURECUBE ? 6u * texture.MipLevels : texture.MipLevels;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layouts[6 * D3D12_REQ_MIP_LEVELS]{};
        UINT64 total = 0;
        Device()->GetCopyableFootprints(&texture, 0, subresources, 0, layouts, nullptr, nullptr, &total);
        if (!total || total > source.Width) return MMS_E_ARGUMENT;
        Check12(Frame::Retain(&frame, destination), "retain native FX asset texture");
        Check12(Frame::Retain(&frame, upload), "retain native FX asset staging buffer");
        auto* commands = AssetCommands(frame);
        for (unsigned i = 0; i < subresources; ++i) {
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = upload;
            from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            from.PlacedFootprint = layouts[i];
            to.pResource = destination;
            to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.SubresourceIndex = i;
            commands->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        const auto ready = Barrier(destination, D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        commands->ResourceBarrier(1, &ready);
        return MMS_OK;
    }

    // A frame owns all upload pages until its actual submission fence
    // completes. Vector growth moves the handles, never the mapped bytes.
    static constexpr size_t uniformPageBytes = 512 * 1024;
    Frame::UniformPage& ReserveUniforms(Frame& frame, size_t bytes, size_t& offset) {
        constexpr auto pageSize = uniformPageBytes;
        if (!bytes || bytes > pageSize) throw std::length_error("invalid constant upload size");
        constexpr size_t alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
        auto cursor = (frame.scriptUniformCursor + alignment - 1) & ~(alignment - 1);
        if (cursor % pageSize + bytes > pageSize) cursor = (cursor + pageSize - 1) & ~(pageSize - 1);
        const auto page = cursor / pageSize;
        if (page == frame.scriptUniformPages.size()) {
            Frame::UniformPage fresh;
            Buffer(fresh.resource, pageSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            const D3D12_RANGE noRead{};
            Check12(fresh.resource->Map(0, &noRead, reinterpret_cast<void**>(&fresh.bytes)), "map native FX uniforms");
            frame.scriptUniformPages.push_back(std::move(fresh));
        }
        auto& upload = frame.scriptUniformPages.at(page);
        offset = cursor % pageSize;
        frame.scriptUniformCursor = cursor + bytes;
        return upload;
    }

    MmsResult QueryDeformerConstants(const FrameDataContext& context, void* output, uint32_t size) noexcept {
        if (!output && !size) return MMS_OK;
        if (!output || size != sizeof(MmsDx12DeformerConstantsV1)) return MMS_E_ARGUMENT;
        auto& value = *static_cast<MmsDx12DeformerConstantsV1*>(output);
        if (value.h.size != sizeof(value) || value.h.major != 1 || value.h.minor) return MMS_E_VERSION;
        if (!value.bytes || value.bytes > MMS_DX12_DEFORMER_CONSTANT_BYTES || value.reserved) return MMS_E_ARGUMENT;
        try {
            size_t offset;
            auto& page = ReserveUniforms(frames[context.slot], value.bytes, offset);
            value.cpu = page.bytes + offset;
            value.gpu = page.resource->GetGPUVirtualAddress() + offset;
            return MMS_OK;
        } catch (const std::bad_alloc&) {
            return MMS_E_MEMORY;
        } catch (...) {
            return MMS_E_FAILED;
        }
    }

    D3D12_GPU_VIRTUAL_ADDRESS UploadScriptUniforms(Frame& frame, ID3D12GraphicsCommandList* commands,
        const std::vector<uint8_t>& bytes, const std::vector<ScriptUniformPatch>& patches) {
        size_t offset;
        auto& upload = ReserveUniforms(frame, bytes.size(), offset);
        std::memcpy(upload.bytes + offset, bytes.data(), bytes.size());
        if (patches.empty()) return upload.resource->GetGPUVirtualAddress() + offset;
        constexpr auto constantState = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        if (!upload.gpu) Buffer(upload.gpu, uniformPageBytes, D3D12_HEAP_TYPE_DEFAULT, constantState);
        auto begin = Barrier(upload.gpu.Get(), constantState, D3D12_RESOURCE_STATE_COPY_DEST);
        commands->ResourceBarrier(1, &begin);
        size_t next = 0;
        const auto copyCpu = [&](size_t end) {
            if (end > next) commands->CopyBufferRegion(upload.gpu.Get(), offset + next,
                upload.resource.Get(), offset + next, end - next);
        };
        for (const auto& patch : patches) {
            copyCpu(patch.destinationOffset);
            Check12(Frame::Retain(&frame, patch.source.Get()), "retain GPU uniform patch");
            commands->CopyBufferRegion(upload.gpu.Get(), offset + patch.destinationOffset,
                patch.source.Get(), patch.sourceOffset, patch.bytes);
            next = patch.destinationOffset + patch.bytes;
        }
        copyCpu(bytes.size());
        auto end = Barrier(upload.gpu.Get(), D3D12_RESOURCE_STATE_COPY_DEST, constantState);
        commands->ResourceBarrier(1, &end);
        return upload.gpu->GetGPUVirtualAddress() + offset;
    }

    void RecordScriptColorMips(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands, ID3D12Resource* resource) {
        const auto desc = resource->GetDesc();
        auto views = frame.scriptMipViews.find(resource);
        if (views == frame.scriptMipViews.end()) {
            const unsigned count = desc.MipLevels - 1;
            const auto available = ScriptDescriptorsPerFrame - frame.scriptMipDescriptors;
            if (frame.scriptInputs.size() * MMS_DX12_GEOMETRY_EXTENDED_INPUTS + count > available)
                throw std::runtime_error("native object FX mip descriptor capacity exceeded");
            const auto index = ScriptDescriptorStart + slot * ScriptDescriptorsPerFrame + available - count;
            const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, count,
                D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            Frame::MipViews prepared{{}, index};
            Check12(Device()->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&prepared.rtv)), "native object FX mip views");
            auto src = srvs->GetCPUDescriptorHandleForHeapStart();
            src.ptr += size_t(index) * srvStep;
            mms::dx12::WriteColorMipViews(Device(), resource, src, prepared.rtv->GetCPUDescriptorHandleForHeapStart());
            views = frame.scriptMipViews.emplace(resource, std::move(prepared)).first;
            frame.scriptMipDescriptors += count;
        }
        auto srv = srvs->GetGPUDescriptorHandleForHeapStart();
        srv.ptr += UINT64(views->second.srvIndex) * srvStep;
        RecordColorMipDraws(frame, commands, resource, srv, views->second.rtv->GetCPUDescriptorHandleForHeapStart());
    }

    void RecordAssetColorMips(Frame& frame, ID3D12GraphicsCommandList* commands, ID3D12Resource* texture, bool wide) {
        // Asset uploads may consume many thousands of views on the first frame.
        // Use independent descriptor pages, retained until the frame fence completes.
        constexpr UINT capacity = 256;
        const UINT count = texture->GetDesc().MipLevels - 1;
        if (frame.assetMipPages.empty() || frame.assetMipPages.back().used + count > capacity) {
            Frame::AssetMipPage page;
            D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, capacity,
                D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
            Check12(Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&page.srv)), "native texture mip SRVs");
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            Check12(Device()->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&page.rtv)), "native texture mip RTVs");
            frame.assetMipPages.push_back(std::move(page));
        }
        auto& page = frame.assetMipPages.back();
        auto cpu = page.srv->GetCPUDescriptorHandleForHeapStart();
        auto gpu = page.srv->GetGPUDescriptorHandleForHeapStart();
        auto target = page.rtv->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += size_t(page.used) * srvStep;
        gpu.ptr += UINT64(page.used) * srvStep;
        target.ptr += size_t(page.used) * rtvStep;
        page.used += count;
        mms::dx12::WriteColorMipViews(Device(), texture, cpu, target);
        commands->SetGraphicsRootSignature(drawRoot.Get());
        SetGeometryHeaps(frame, commands, page.srv.Get());
        RecordColorMipDraws(frame, commands, texture, gpu, target, wide);
    }

    static ComPtr<ID3DBlob> CompileColorMipPixelShader(bool wide) {
        auto shader = std::string("#define MMS_MIP_TEXTURE t63\n#define MMS_MIP_SAMPLER s15\n") +
            mms::dx12::ColorMipShader;
        if (wide) shader += R"(
float4 WideDownsample(float2 uv : TEXCOORD0) : SV_Target {
    uint w, h;
    Source.GetDimensions(w, h);
    bool wideX = w > 1 && (w & 1) && h > 1;
    bool wideY = h > 1 && (h & 1);
    if (!wideX && !wideY) return Downsample(uv);

    // For an odd source length n, output i blends texels 2i, 2i+1 and 2i+2.
    // The measured middle and last weights are .5 + (uv-.5)/n and (i+1)/n.
    // Two linear samples per odd axis implement that separable kernel.
    float2 stepUV = rcp(float2(w, h));
    float2 lo = uv + (uv * stepUV - .5) * stepUV;
    float2 hi = uv + ((1 - uv) * stepUV + .5) * stepUV;
    if (!wideX) return .5 * (Downsample(float2(uv.x, lo.y)) + Downsample(float2(uv.x, hi.y)));
    if (!wideY) return .5 * (Downsample(float2(lo.x, uv.y)) + Downsample(float2(hi.x, uv.y)));
    return .25 * (Downsample(lo) + Downsample(hi) +
                  Downsample(float2(lo.x, hi.y)) + Downsample(float2(hi.x, lo.y)));
}
)";
        return Compile(shader.c_str(), wide ? "WideDownsample" : "Downsample", "ps_5_1");
    }

    static ID3DBlob* ColorMipPixelShader(bool wide) {
        if (wide) {
            static const auto code = CompileColorMipPixelShader(true);
            return code.Get();
        }
        static const auto code = CompileColorMipPixelShader(false);
        return code.Get();
    }

    void RecordColorMipDraws(Frame& frame, ID3D12GraphicsCommandList* commands, ID3D12Resource* resource,
                             D3D12_GPU_DESCRIPTOR_HANDLE srv, D3D12_CPU_DESCRIPTOR_HANDLE rtv, bool wide = false) {
        const auto format = resource->GetDesc().Format;
        const auto key = std::make_pair(format, wide);
        auto pipeline = colorMipPipelines.find(key);
        if (pipeline == colorMipPipelines.end()) {
            auto* vertex = FullscreenVertexShader();
            auto* pixel = ColorMipPixelShader(wide);
            auto state = drawPipelines[0];
            state.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
            state.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
            state.NumRenderTargets = 1;
            state.RTVFormats[0] = format;
            state.DSVFormat = DXGI_FORMAT_UNKNOWN;
            state.SampleDesc = {1, 0};
            state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            state.DepthStencilState.DepthEnable = state.DepthStencilState.StencilEnable = FALSE;
            state.BlendState.RenderTarget[0].BlendEnable = FALSE;
            ComPtr<ID3D12PipelineState> prepared;
            Check12(Device()->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&prepared)), "native object FX mip pipeline");
            pipeline = colorMipPipelines.emplace(key, std::move(prepared)).first;
        }
        // Keep the active geometry root signature and heaps while downsampling.
        BindScriptSamplers(frame, commands, 1);
        commands->SetPipelineState(pipeline->second.Get());
        mms::dx12::RecordColorMips(commands, resource, srv, rtv, srvStep, rtvStep, 14);
    }

    void RecordGeometryScript(Frame& frame, unsigned slot, ID3D12GraphicsCommandList* commands, const Draw& draw,
        D3D12_GPU_VIRTUAL_ADDRESS hostConstants, const MmsDx12GeometryScriptV1& script,
        const std::vector<MmsDx12GeometryCommandV1>& operations,
        std::vector<ScriptBindings>& bindings, size_t captureDrawIndex = SIZE_MAX) {
        if (operations.empty()) return;
        for (size_t index = 0; index < operations.size(); ++index) {
            const auto& action = operations[index];
            auto& binding = bindings[index];
            const auto op = action.op & MMS_DX12_GEOMETRY_SCRIPT_OP_MASK;
            const auto autoMips = (action.op & MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_MASK) >>
                MMS_DX12_GEOMETRY_SCRIPT_AUTO_MIPS_SHIFT;
            const bool gpuDepth = op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE;
            const bool clearDepth = gpuDepth || op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH;
            const auto retain = [&](const MmsDx12GeometrySurfaceV1& surface) {
                if (!surface.resource) return;
                Check12(Frame::Retain(&frame, surface.resource), "retain native script target");
                Check12(Frame::Retain(&frame, surface.heap), "retain native script target view");
            };
            if (!binding.simpleReplay && op != MMS_DX12_GEOMETRY_SCRIPT_CLEAR_COLOR) retain(action.depth);
            std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 4> colors{};
            std::array<D3D12_RESOURCE_BARRIER, 4 + MMS_DX12_GEOMETRY_EXTENDED_INPUTS> barriers{};
            unsigned transitions = 0;
            constexpr auto scriptRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            if (!clearDepth) for (unsigned i = 0; i < action.colorCount; ++i) {
                const auto& surface = action.colors[i];
                if (!surface.view.ptr) {
                    colors[i] = NullColorView(action.colors[0].samples.Count);
                    continue;
                }
                colors[i] = surface.view;
                if (binding.simpleReplay) continue;
                retain(surface);
                if (surface.resource && std::none_of(std::begin(script.colors), std::end(script.colors),
                        [&](const auto& base) { return SameScriptColor(Device(), base, surface); })) {
                    auto& barrier = barriers[transitions++];
                    barrier = Barrier(surface.resource, scriptRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    barrier.Transition.Subresource = ScriptColorSubresource(Device(), surface);
                }
            }
            const unsigned width = action.colors[0].width, height = action.colors[0].height;
            if (action.pipeline) {
                if (binding.pipeline) frame.materialPipelines.push_back(std::move(binding.pipeline));
                if (!binding.inputTable.ptr) binding.inputTable = ScriptInputTable(frame, slot, binding.inputs);
                commands->SetGraphicsRootDescriptorTable(7, binding.inputTable);
                if (!binding.simpleReplay) for (const auto& input : binding.inputs) {
                    if (!input.resource || !(input.resource->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))
                        continue;
                    const auto end = barriers.begin() + transitions;
                    if (std::none_of(barriers.begin(), end, [&](const auto& barrier) {
                            return barrier.Transition.pResource == input.resource;
                        }))
                        barriers[transitions++] = Barrier(input.resource, D3D12_RESOURCE_STATE_DEPTH_WRITE, scriptRead);
                }
            }
            if (transitions) commands->ResourceBarrier(transitions, barriers.data());
            if (op == MMS_DX12_GEOMETRY_SCRIPT_CLEAR_COLOR) {
                for (unsigned i = 0; i < action.colorCount; ++i) {
                    if (!action.colors[i].view.ptr) continue;
                    D3D12_RECT clip{0, 0, LONG(std::min(width, action.colors[i].width)),
                        LONG(std::min(height, action.colors[i].height))};
                    commands->ClearRenderTargetView(colors[i], action.color, 1, &clip);
                }
            } else if (clearDepth) {
                if (action.depth.view.ptr) {
                    const auto format = action.depth.format;
                    const auto flags = format == DXGI_FORMAT_D24_UNORM_S8_UINT || format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT
                        ? D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL : D3D12_CLEAR_FLAG_DEPTH;
                    D3D12_RECT clip{0, 0, LONG(std::min(width, action.depth.width)), LONG(std::min(height, action.depth.height))};
                    if (gpuDepth) {
                        ID3D12PipelineState* pipeline = nullptr;
                        Check12(scriptDepthClear.Pipeline(Device(), drawRoot.Get(), action.depth, Compile, pipeline),
                            "native object FX depth value pipeline");
                        auto* source = bindings[index].depthValue.Get();
                        Check12(Frame::Retain(&frame, source), "retain native depth value");
                        if (flags & D3D12_CLEAR_FLAG_STENCIL)
                            commands->ClearDepthStencilView(action.depth.view, D3D12_CLEAR_FLAG_STENCIL, 0, 0, 1, &clip);
                        mms::dx12::DepthValueClear::Record(commands, pipeline, 11, source, action.depth, clip);
                        commands->SetGraphicsRootConstantBufferView(11, hostConstants);
                    } else commands->ClearDepthStencilView(action.depth.view, flags, action.clearDepth, 0, 1, &clip);
                }
            } else {
                SetScriptViewport(commands, width, height,
                    (action.op & MMS_DX12_GEOMETRY_SCRIPT_LEGACY_PIXEL_CENTER) ? .5f : 0.f);
                const auto* depth = action.depth.view.ptr ? &action.depth.view : nullptr;
                commands->OMSetRenderTargets(action.colorCount, colors.data(), FALSE, depth);
                commands->SetGraphicsRoot32BitConstants(6, MMS_DX12_GEOMETRY_SCRIPT_WORDS, action.constants, 0);
                commands->OMSetStencilRef(action.stencilRef);
                commands->SetPipelineState(action.pipeline);
                const float pixelSize[]{1.f / width, 1.f / height,
                    float(script.colors[0].width), float(script.colors[0].height)};
                commands->SetGraphicsRoot32BitConstants(8, 4, pixelSize, 0);
                // A split material reuses these frame-local bindings. Passes
                // which transition a resource still emit both barriers per run.
                binding.simpleReplay = !transitions;
                for (unsigned stage = 0; stage < 2; ++stage) {
                    BindScriptSamplers(frame, commands, stage, &binding);
                    const auto& uniforms = binding.uniforms[stage];
                    const auto b0 = stage ? 11u : 1u;
                    const bool useB0 = (binding.register0Stages & (1u << stage)) && !uniforms.empty();
                    auto& address = binding.uploadedUniforms[stage];
                    if (!uniforms.empty() && !address)
                        address = UploadScriptUniforms(frame, commands, uniforms, binding.uniformPatches[stage]);
                    commands->SetGraphicsRootConstantBufferView(b0, useB0 ? address : hostConstants);
                    if (!useB0 && !uniforms.empty()) commands->SetGraphicsRootConstantBufferView(9 + stage, address);
                }
                const bool blendFactor = op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BLEND_FACTOR ||
                    op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER_BLEND_FACTOR;
                if (blendFactor) commands->OMSetBlendFactor(action.color);
                if (op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER ||
                    op == MMS_DX12_GEOMETRY_SCRIPT_DRAW_BUFFER_BLEND_FACTOR) {
                    if (captureDrawIndex != SIZE_MAX) UnbindMeshCaptureSlice(commands);
                    commands->DrawInstanced(6, 1, 0, 0);
                } else {
                    if (captureDrawIndex != SIZE_MAX) {
                        const auto slice = AllocateMeshCaptureSlice(commands, captureDrawIndex, 1u);
                        BindMeshCaptureSlice(commands, slice);
                        commands->DrawIndexedInstanced(draw.count, 1, draw.first, 0, 0);
                        UnbindMeshCaptureSlice(commands);
                    } else {
                        commands->DrawIndexedInstanced(draw.count, 1, draw.first, 0, 0);
                    }
                }
                if (blendFactor) {
                    constexpr float defaultBlendFactor[]{1.f, 1.f, 1.f, 1.f};
                    commands->OMSetBlendFactor(defaultBlendFactor);
                }
            }
            if (transitions) {
                for (unsigned i = 0; i < transitions; ++i)
                    std::swap(barriers[i].Transition.StateBefore, barriers[i].Transition.StateAfter);
                commands->ResourceBarrier(transitions, barriers.data());
            }
            if (autoMips) for (unsigned color = 0; color < action.colorCount; ++color)
                if (autoMips & (1u << color)) RecordScriptColorMips(frame, slot, commands, action.colors[color].resource);
        }

        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 4> original{};
        unsigned count = 0;
        for (unsigned i = 0; i < original.size(); ++i) {
            const auto& color = script.colors[i];
            if (color.view.ptr) {
                original[i] = color.view;
                count = i + 1;
            } else {
                original[i] = NullColorView(script.colors[0].samples.Count);
            }
        }
        commands->OMSetRenderTargets(count, original.data(), FALSE, script.depth.view.ptr ? &script.depth.view : nullptr);
        commands->OMSetStencilRef(0);
        SetScriptViewport(commands, script.colors[0].width, script.colors[0].height);
    }
