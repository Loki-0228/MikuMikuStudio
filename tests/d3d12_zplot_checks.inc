// The same selector observes all material stages in the projection fixture.
struct ZPlotProbe {
    enum class Mode { Disabled, Sampler, Stock, MaterialFirst, MaterialLast, HideFirst, HideLast, DeclineLast, Snapshot, Fixed, Shader };
    Mode mode = Mode::Disabled;
    unsigned subsets = 0, tailSlot = 0, addressMask = 0;
    DWORD expectedW = 0;
    bool valid = true, pointMip = false, accepted = false;
    bool replaced = false;

    static bool HasModelName(const MmsDx12ViewportMaterialIdentityV1& id, bool replacement = false) noexcept {
        if (id.modelSlot != 0 || id.materialIndex >= 2 || !id.materialName) return false;
        const auto* expected = replacement ? (id.materialIndex ? L"" : L"New material")
                                          : (id.materialIndex ? L"English fallback" : L"衣装");
        return std::wcscmp(id.materialName, expected) == 0;
    }

    bool HasAddress(const MmsDx12MaterialDrawV1& draw, DWORD uv) const noexcept {
        const auto* scene = draw.script.scene;
        MmsDx12SamplerStateSnapshotV1 state{};
        state.base.h = {sizeof(state), 1, 0};
        return scene && scene->readObject &&
            scene->readObject(scene->offscreen, MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE,
                0, nullptr, -1, &state.base) == MMS_OK && (state.pixelMask & 1u) &&
            state.pixel[0].addressU == uv && state.pixel[0].addressV == uv && state.pixel[0].addressW == expectedW;
    }

    void CheckAddress(const MmsDx12MaterialDrawV1& draw, uint32_t stage) noexcept {
        const bool shader = mode == Mode::Shader;
        if (shader && stage == MMS_DX12_GEOMETRY_ZPLOT) return;
        const bool accessory = (draw.material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) != 0;
        const auto body = shader ? MMS_DX12_GEOMETRY_OBJECT_SS : MMS_DX12_GEOMETRY_OBJECT;
        valid &= stage == body || (!accessory && stage == MMS_DX12_GEOMETRY_EDGE);
        const auto index = accessory ? draw.identity.modelSlot : draw.identity.materialIndex;
        if (index >= 2) { valid = false; return; }
        const auto bit = 1u << (index + (accessory ? 0 : stage == MMS_DX12_GEOMETRY_EDGE ? 4 : 2));
        const auto uv = accessory ? (index == tailSlot ? D3DTADDRESS_WRAP : D3DTADDRESS_MIRROR)
                                  : (shader ? D3DTADDRESS_MIRROR : D3DTADDRESS_CLAMP);
        valid &= !(addressMask & bit) && HasAddress(draw, uv);
        addressMask |= bit;
    }

    void Select(const MmsDx12MaterialDrawV1& draw, bool* ready) noexcept {
        const auto subset = draw.identity.materialIndex;
        if (mode == Mode::Snapshot) {
            const auto index = subsets++;
            const auto uv = index == tailSlot ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP;
            valid &= index < 4 && bool(draw.material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) == (index < 2) &&
                draw.identity.modelSlot == (index < 2 ? index : 0u) && subset == (index < 2 ? 0u : index - 2) &&
                HasAddress(draw, uv);
            return;
        }
        const bool twoSided = mode != Mode::Sampler || subset != 0;
        valid &= subset == subsets++ && ready && !*ready && draw.pipeline &&
            draw.pipeline->RTVFormats[0] == DXGI_FORMAT_R32_FLOAT &&
            draw.pipeline->RasterizerState.CullMode == (twoSided ? D3D12_CULL_MODE_NONE : D3D12_CULL_MODE_BACK);
        if (!valid || mode == Mode::Stock) return;
        if (mode == Mode::HideFirst || mode == Mode::HideLast) {
            if (subset != (mode == Mode::HideFirst ? 0u : 1u)) return;
            valid &= draw.program.submit(draw.program.context, nullptr, 0) == MMS_OK && *ready;
            return;
        }
        if (mode == Mode::MaterialFirst || mode == Mode::MaterialLast) {
            if (subset != (mode == Mode::MaterialFirst ? 0u : 1u)) return;
            // Require the selected subset's own b0 record on either side
            // of a stock run before writing the same depth.
            constexpr char shader[] = R"(
cbuffer Draw : register(b0) { float4 emissive : packoffset(c11); };
float main(float4 p : SV_Position) : SV_Target0 { return emissive.x == .375f ? p.z : 1.f; }
)";
            Microsoft::WRL::ComPtr<ID3DBlob> ps;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
            auto desc = *draw.pipeline;
            valid = SUCCEEDED(graphics_runtime::Compile(shader, sizeof(shader) - 1, "ZPlot material", nullptr,
                nullptr, "main", "ps_5_1", 0, 0, &ps, nullptr));
            if (!valid) return;
            desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            valid = SUCCEEDED(draw.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)));
            auto* state = pipeline.Get();
            valid = valid && draw.program.submit(draw.program.context, &state, 1) == MMS_OK && *ready;
            return;
        }
        if (!subset) return;
        if (mode == Mode::DeclineLast) {
            valid &= draw.script.submit(draw.program.context, nullptr, 0) == MMS_OK && *ready;
            *ready = false;
            return;
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS19 options{};
        pointMip = SUCCEEDED(draw.device->CheckFeatureSupport(
            D3D12_FEATURE_D3D12_OPTIONS19, &options, sizeof(options))) && options.AnisoFilterWithPointMipSupported;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
        if (FAILED(draw.device->CreateGraphicsPipelineState(draw.pipeline, IID_PPV_ARGS(&pipeline)))) {
            valid = false;
            return;
        }
        MmsDx12GeometryCommandV1 command{};
        command.op = MMS_DX12_GEOMETRY_SCRIPT_DRAW;
        command.pipeline = pipeline.Get();
        command.colorCount = 1;
        command.colors[0] = draw.script.colors[0];
        command.depth = draw.script.depth;
        D3D12_SAMPLER_DESC sampler{};
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxAnisotropy = 4;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        MmsDx12GeometryUniformDataV1 uniforms{};
        uniforms.samplers[1] = &sampler;
        uniforms.samplerMasks[1] = 1;
        const auto submit = [&](D3D12_FILTER filter) {
            sampler.Filter = filter;
            return draw.uniforms.submit(draw.program.context, &command, &uniforms, 1);
        };
        valid &= submit(static_cast<D3D12_FILTER>(0x56)) == MMS_E_ARGUMENT && !*ready;
        const auto result = submit(D3D12_FILTER_MIN_MAG_ANISOTROPIC_MIP_POINT);
        accepted = result == MMS_OK && *ready;
        if (!pointMip)
            valid &= result == MMS_E_ARGUMENT && !*ready && submit(D3D12_FILTER_ANISOTROPIC) == MMS_OK && *ready;
    }
};
