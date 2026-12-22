// Exercise the DLL's callbacks and shaders with a minimal WARP, hardware compute or DXR host.
#include "plugin.cpp"
#include <DirectXPackedVector.h>
#include <stdexcept>

namespace {
void Require(bool pass, const char* message) {
    if (!pass) throw std::runtime_error(message);
}

struct Capture {
    std::vector<ComPtr<IUnknown>> keep;
    std::vector<MmsDx12FrameLayerV1> layers;
    MmsDx12ViewportMaterialStyleV1 styles[2]{};
    MmsDx12ViewportMaterialShadowV1 shadows[2]{};
    static MmsResult MMS_CALL Retain(void* context, IUnknown* object) {
        if (!object) return MMS_E_ARGUMENT;
        static_cast<Capture*>(context)->keep.emplace_back(object);
        return MMS_OK;
    }
    static MmsResult MMS_CALL Publish(void* context, const MmsDx12ViewportFrameV1*, const MmsDx12FrameLayerV1* layer) {
        static_cast<Capture*>(context)->layers.push_back(*layer);
        return MMS_OK;
    }
};

enum class Backend { Warp, Compute, Dxr };

void TestCatalogOnly() {
    MmsDx12ViewportRecordV1 callback = nullptr;
    MmsDx12ViewportApiV1 viewport{};
    viewport.context = &callback;
    viewport.setLayerProducer = [](void* context, int32_t, MmsDx12ViewportRecordV1 record,
                                   MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
        if (bool(record) != bool(retire) || bool(record) != bool(user)) return MMS_E_ARGUMENT;
        *static_cast<MmsDx12ViewportRecordV1*>(context) = record;
        return MMS_OK;
    };
    viewport.setEditorWindow = [](void*, HWND) -> MmsResult { return MMS_OK; };
    Plugin plugin({}, viewport, {});
    Require(SetViewportMode(plugin, ViewportMode::Catalog) == MMS_OK && callback, "observe viewport materials");
    MmsCommandStateV1 state{};
    state.h = Header<MmsCommandStateV1>();
    Require(GetState(&plugin, {}, &state) == MMS_OK && !state.checked &&
            GetLayerState(&plugin, {}, &state) == MMS_OK && !state.checked, "editor must not enable tracing");
    const MmsDx12ViewportMaterialIdentityV1 id{L"prop.x", L"glass", 4, 2};
    const MmsDx12ViewportMaterialV1 material{6, 12, MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY};
    MmsDx12ViewportFrameV1 frame{};
    frame.h = Header<MmsDx12ViewportFrameV1>();
    frame.materials = &material;
    frame.materialIdentities = &id;
    frame.materialCount = 1;
    Require(callback(&plugin, &frame) == MMS_E_NOT_READY && !plugin.renderer.device &&
            plugin.catalog.size() == 1 && plugin.catalog.front().key == MaterialKey{L"prop.x", 4, 2} &&
            plugin.catalog.front().accessory && plugin.catalog.front().indexCount == 12,
            "copy real accessory identity without recording GPU work");
    frame.materialCount = 0;
    frame.isVideoExport = 1;
    callback(&plugin, &frame);
    Require(plugin.catalog.size() == 1, "export frames leave editor materials alone");
    frame.isVideoExport = 0;
    callback(&plugin, &frame);
    Require(plugin.catalog.empty(), "object removal while tracing is off");
    ReleaseEditor(plugin);
    Require(!callback && plugin.mode == ViewportMode::Off, "close editor removes observer");
}

void Run(Backend backend) {
    Require(SetEnvironmentVariableW(L"MMS_PATH_TRACING_SOFTWARE", backend == Backend::Compute ? L"1" : L"0"),
            "select tracing backend");
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    if (backend != Backend::Warp) {
        for (UINT i = 0; factory->EnumAdapters(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
            ComPtr<ID3D12Device> candidate;
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
            if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&candidate))) ||
                IsWarpDevice(candidate.Get())) continue;
            if (backend == Backend::Dxr &&
                (FAILED(candidate->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) ||
                 options.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)) continue;
            device = std::move(candidate);
            break;
        }
        Require(!!device, backend == Backend::Dxr ? "no DXR 1.1 adapter" : "no hardware adapter");
    } else {
        Check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
        Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    }
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    Check(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)));
    Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    Check(list->Close());
    Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    UINT64 sequence = 0;
    Capture capture;
    MmsHostV1 host{};
    host.log = [](void*, uint32_t, MmsString s) { std::printf("%.*s\n", int(s.bytes), s.data); };
    MmsDx12ViewportApiV1 viewport{};
    viewport.context = &capture;
    viewport.publishLayer = Capture::Publish;
    Plugin plugin(host, viewport, {});
    plugin.project.render.samplesPerPixel = 2;
    plugin.project.render.maxBounces = 1;
    plugin.project.render.denoisePasses = 0;
    plugin.project.accumulationFrames = 2;
    plugin.project.layer.blendMode = MMS_DX12_LAYER_BLEND_DEPTH_COMPOSITE;
    plugin.project.layer.publishDirectAov = true;

    struct Vertex { float x, y, z, nx = 0, ny = 0, nz = -1, u = 0, v = 0; };
    const Vertex vertices[]{{-.8f,-.8f,1}, {0,.8f,1}, {.8f,-.8f,1},
                            {-.8f,-.8f,2}, {0,.8f,2}, {.8f,-.8f,2}};
    const uint32_t indices[]{0,1,2,3,4,5};
    const auto upload = [&](const auto& data) {
        auto buffer = MakeBuffer(device.Get(), sizeof(data), D3D12_HEAP_TYPE_UPLOAD,
                                 D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
        void* mapped;
        Check(buffer->Map(0, nullptr, &mapped));
        std::memcpy(mapped, &data, sizeof(data));
        buffer->Unmap(0, nullptr);
        return buffer;
    };
    auto vb = upload(vertices), ib = upload(indices);
    MmsDx12ViewportMaterialV1 materials[]{
        {0, 3, MMS_DX12_VIEWPORT_MATERIAL_ALPHA, 0, {1,1,1,.25f}}, {3, 3, 0, 0, {1,1,1,1}}};
    const MmsDx12ViewportMaterialIdentityV1 identities[]{{L"front", L"A", 0, 0}, {L"back", L"B", 1, 0}};
    MmsDx12ViewportFrameV1 frame{};
    frame.h = Header<MmsDx12ViewportFrameV1>();
    frame.deviceGeneration = frame.sceneRevision = 1;
    frame.device = device.Get();
    frame.commands = list.Get();
    frame.width = frame.height = 16;
    frame.retain = Capture::Retain;
    frame.lifetime = &capture;
    for (auto mode : {ViewportMode::Off, ViewportMode::Preview, ViewportMode::Catalog, ViewportMode::Layer}) {
        plugin.mode = mode;
        Require(PrepareFxRadiance(&plugin, &frame) == MMS_E_NOT_FOUND && capture.layers.empty(),
                "FX replay requires active indirect takeover");
    }
    plugin.preview = plugin.project;
    plugin.preview->layer.lightingTakeover = true;
    Require(PrepareFxRadiance(&plugin, &frame) == MMS_OK && capture.layers.empty(), "indirect-only FX replay");
    plugin.preview->layer.sceneDirect = true;
    plugin.preview->render.lighting.sunIntensity = 2.5f;
    Require(PrepareFxRadiance(&plugin, &frame) == MMS_OK && capture.layers.size() == 1, "FX key hint");
    const auto& keyHint = capture.layers.front();
    Require(!std::strcmp(keyHint.name, "dxr.fxKey") && keyHint.color && keyHint.colorFormat == DXGI_FORMAT_R32_FLOAT &&
            keyHint.colorState == D3D12_RESOURCE_STATE_GENERIC_READ && keyHint.blendMode == MMS_DX12_LAYER_BLEND_NONE &&
            !(keyHint.flags & MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE), "non-composited FX key hint");
    void* gain = nullptr;
    Check(keyHint.color->Map(0, nullptr, &gain));
    Require(*static_cast<float*>(gain) == 2.5f, "FX key gain");
    keyHint.color->Unmap(0, nullptr);
    plugin.preview->render.maxBounces = 0;
    Require(PrepareFxRadiance(&plugin, &frame) == MMS_E_NOT_FOUND, "no FX replay without a bounce");
    plugin.preview.reset();
    frame.vertices = vb.Get();
    frame.indices = ib.Get();
    frame.vertexCount = frame.indexCount = 6;
    frame.vertexStride = sizeof(Vertex);
    frame.normalOffset = offsetof(Vertex, nx);
    frame.uvOffset = offsetof(Vertex, u);
    frame.materials = materials;
    frame.materialIdentities = identities;
    frame.materialCount = 2;
    const auto project = [&](FXMMATRIX projection) {
        XMFLOAT4X4 wvp;
        XMStoreFloat4x4(&wvp, projection);
        std::memcpy(frame.unjitteredWorldViewProjection, &wvp, sizeof(wvp));
        std::memcpy(frame.worldViewProjection, &wvp, sizeof(wvp));
    };
    project(XMMatrixPerspectiveFovLH(XM_PIDIV2, 1, .1f, 10));
    constexpr UINT pitch = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT, plane = 16 * pitch;
    auto readback = MakeBuffer(device.Get(), plane * 9, D3D12_HEAP_TYPE_READBACK,
                               D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_FLAG_NONE);
    constexpr auto shaderRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    std::vector<std::pair<ComPtr<ID3D12Resource>, ComPtr<ID3D12Resource>>> pendingTextures;
    XMFLOAT4 visibility{}, indirect{}, lights{}, sun{};
    XMFLOAT4 reflection{}, transmission{}, specular{}, backlight{};
    bool expectPaths = false;
    uint32_t beautyRgb = 0, directRgb = 0;
    const auto record = [&](uint32_t slot, float expectedZ, int alpha, bool retire = false, float toonGrade = -1) {
        capture.keep.clear();
        capture.layers.clear();
        frame.slot = slot;
        Check(allocator->Reset());
        Check(list->Reset(allocator.Get(), nullptr));
        for (const auto& [texture, buffer] : pendingTextures) {
            if (!buffer) continue;
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = texture.Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.pResource = buffer.Get();
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            const auto desc = texture->GetDesc();
            src.PlacedFootprint = {0, {desc.Format, UINT(desc.Width), desc.Height, 1, pitch}};
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            Transition(list.Get(), texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, shaderRead);
        }
        Require(RecordNamedLayer(&plugin, &frame) == MMS_OK, "layer recording");
        Require(!!plugin.renderer.dxrDevice == (backend == Backend::Dxr), "unexpected tracing backend");
        const auto& settings = !frame.isVideoExport && plugin.preview ? *plugin.preview : plugin.project;
        const auto& layerSettings = settings.layer;
        const auto& map = settings.environment.image ? settings.environment.image : plugin.defaultEnvironment;
        MmsDx12FrameLayerV1 backdrop{};
        if (layerSettings.showEnvironmentBackground && map) {
            Require(!capture.layers.empty(), "background publication");
            backdrop = capture.layers.front();
            capture.layers.erase(capture.layers.begin());
            Require(!std::strcmp(backdrop.name, "scene.background") && backdrop.color &&
                    backdrop.colorFormat == DXGI_FORMAT_B8G8R8A8_UNORM && backdrop.colorState == shaderRead &&
                    backdrop.blendMode == MMS_DX12_LAYER_BLEND_NONE && !backdrop.flags &&
                    backdrop.width == frame.width && backdrop.height == frame.height,
                    "background must be an independent display layer before geometry");
        }
        const bool lighting = layerSettings.lightingTakeover;
        const bool sceneDirect = lighting && layerSettings.sceneDirect;
        const UINT baseCount = sceneDirect ? 4u : 2u;
        Require(capture.layers.size() == baseCount * (expectPaths ? 2u : 1u) && plugin.renderer.slots.count(slot),
                "slot or publication count");
        auto& layer = capture.layers[0];
        auto& direct = capture.layers[1];
        if (backdrop.color && !lighting)
            Require(layer.flags & MMS_DX12_LAYER_FLAG_HAS_ALPHA, "background keeps beauty transparent");
        if (lighting) {
            Require(!std::strcmp(layer.name, "dxr.visibility") && !std::strcmp(direct.name, "dxr.indirect"),
                    "lighting pair");
            Require(layer.colorFormat == DXGI_FORMAT_R32G32B32A32_FLOAT &&
                    direct.colorFormat == DXGI_FORMAT_R16G16B16A16_FLOAT, "lighting formats");
            if (sceneDirect) {
                const auto& extra = capture.layers[2];
                Require(!std::strcmp(extra.name, "dxr.lights") && extra.color && extra.color != direct.color &&
                        extra.colorFormat == DXGI_FORMAT_R16G16B16A16_FLOAT &&
                        extra.color->GetDesc().Format == extra.colorFormat &&
                        extra.width == frame.width && extra.height == frame.height &&
                        (extra.flags & MMS_DX12_LAYER_FLAG_HAS_ALPHA), "extra lights layer");
                const auto& key = capture.layers[3];
                Require(!std::strcmp(key.name, "dxr.sun") && key.color && key.color != extra.color &&
                        key.colorFormat == DXGI_FORMAT_R16G16B16A16_FLOAT &&
                        key.color->GetDesc().Format == key.colorFormat, "system key light layer");
            }
            if (expectPaths) {
                const char* names[]{"dxr.reflection", "dxr.transmission", "dxr.specular", "dxr.backlight"};
                for (UINT i = 0; i < baseCount; ++i) {
                    const auto& path = capture.layers[baseCount + i];
                    Require(!std::strcmp(path.name, names[i]) && path.color &&
                            path.colorFormat == DXGI_FORMAT_R16G16B16A16_FLOAT &&
                            path.color->GetDesc().Format == path.colorFormat && (path.flags & MMS_DX12_LAYER_FLAG_HAS_ALPHA) &&
                            path.width == frame.width && path.height == frame.height, "FX path layer contract");
                    for (UINT j = 0; j < baseCount + i; ++j)
                        Require(path.color != capture.layers[j].color, "FX path cannot alias another output");
                }
            }
            for (const auto& input : capture.layers) {
                Require(input.blendMode == MMS_DX12_LAYER_BLEND_NONE && !(input.flags & MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE)
                        && (input.flags & MMS_DX12_LAYER_FLAG_LINEAR_COLOR), "linear data without auto-compositing");
                Require(input.colorState == (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                             D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE), "lighting shader resource state");
            }
        } else {
            Require(!std::strcmp(layer.name, "dxr.beauty") && !std::strcmp(direct.name, "dxr.direct"), "layer names");
        }
        Require(layer.colorFormat == layer.color->GetDesc().Format && direct.colorFormat == direct.color->GetDesc().Format,
                "published format matches resource after mode switch");
        const bool depth = !lighting && expectedZ >= 0;
        Require(depth == !!layer.depth && (!depth || layer.depthFormat == DXGI_FORMAT_R32_FLOAT), "depth publication");
        const auto copy = [&](ID3D12Resource* texture, D3D12_RESOURCE_STATES state, UINT offset) {
            D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
            src.pResource = texture;
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.pResource = readback.Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint = {offset, {texture->GetDesc().Format, frame.width, frame.height, 1, pitch}};
            Transition(list.Get(), texture, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            Transition(list.Get(), texture, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        };
        copy(layer.color, layer.colorState, 0);
        if (backdrop.color) copy(backdrop.color, backdrop.colorState, plane * 8);
        copy(direct.color, direct.colorState, plane);
        if (depth) copy(layer.depth, layer.depthState, plane * 2);
        for (UINT i = 2; i < capture.layers.size(); ++i)
            copy(capture.layers[i].color, capture.layers[i].colorState, plane * i);
        Check(list->Close());
        if (retire) Retire(&plugin, frame.deviceGeneration);
        ID3D12CommandList* submitted[]{list.Get()};
        queue->ExecuteCommandLists(1, submitted);
        Check(queue->Signal(fence.Get(), ++sequence));
        HANDLE completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(completed != nullptr, "completion event");
        const auto status = fence->SetEventOnCompletion(sequence, completed);
        // WARP may spend several minutes compiling the full software tracing shader.
        const auto wait = SUCCEEDED(status) ? WaitForSingleObject(completed, 600000) : WAIT_FAILED;
        CloseHandle(completed);
        Check(status);
        Require(wait == WAIT_OBJECT_0, "GPU fence timeout");
        Check(device->GetDeviceRemovedReason());
        for (auto& entry : pendingTextures) entry.second.Reset();
        void* data;
        Check(readback->Map(0, nullptr, &data));
        auto* bytes = static_cast<const uint8_t*>(data);
        if (backdrop.color) {
            const auto* pixel = bytes + 8 * plane;
            Require(pixel[3] == 255, "opaque background");
            const auto& light = settings.render.lighting;
            for (int i = 0; i < 3; ++i) {
                const auto x = std::max(0.f, map->pixels[0][2 - i] * light.hdrBackground * light.exposure * .8f - .004f);
                const float display = x * (6.2f * x + .5f) / (x * (6.2f * x + 1.7f) + .06f);
                Require(std::abs(pixel[i] - 255 * display) <= 1.f, "environment display exposure or channel order");
            }
        }
        if (lighting) {
            const auto x = frame.width / 2, row = frame.height / 2 * pitch;
            std::memcpy(&visibility, bytes + row + x * sizeof(XMFLOAT4), sizeof(visibility));
            const auto readHalf = [&](XMFLOAT4& pixel, UINT offset) {
                DirectX::PackedVector::XMHALF4 half;
                std::memcpy(&half, bytes + offset + row + x * sizeof(half), sizeof(half));
                XMStoreFloat4(&pixel, DirectX::PackedVector::XMLoadHalf4(&half));
            };
            readHalf(indirect, plane);
            if (expectPaths) {
                readHalf(reflection, plane * baseCount);
                readHalf(transmission, plane * (baseCount + 1));
                if (sceneDirect) {
                    readHalf(specular, plane * (baseCount + 2));
                    readHalf(backlight, plane * (baseCount + 3));
                }
            }
            if (sceneDirect) {
                readHalf(lights, plane * 2);
                readHalf(sun, plane * 3);
                Require(sun.w == (alpha ? 1 + plugin.project.render.lighting.sunIntensity : 0),
                        "key light gain and receiver coverage");
                if (!alpha) Require(!sun.x && !sun.y && !sun.z, "key light leaked onto invalid receiver");
                std::printf("slot %u lights %.3f %.3f %.3f valid %.1f sun %.5f %.5f %.5f gain %.3f\n",
                    slot, lights.x, lights.y, lights.z, lights.w, sun.x, sun.y, sun.z, sun.w - 1);
                Require(lights.w == float(alpha), "extra lights receiver coverage");
                if (!alpha) Require(!lights.x && !lights.y && !lights.z, "extra lights leaked onto invalid receiver");
            }
            std::printf("slot %u visibility %.4f depth %.7f strengths %.3f/%.3f indirect %.3f %.3f %.3f valid %.1f\n",
                slot, visibility.x, visibility.y, visibility.z, visibility.w, indirect.x, indirect.y, indirect.z, indirect.w);
            const float receiverTag = toonGrade >= 0 ? 2 + toonGrade : float(alpha);
            Require(std::abs(indirect.w - receiverTag) < .004f,
                    "takeover coverage and optional Toon coordinate");
            if (expectedZ >= 0) Require(std::abs(visibility.y - expectedZ) < 1e-5f, "takeover first-hit depth");
            if (!alpha) Require(visibility.z == 0 && visibility.w == 0 && !indirect.x && !indirect.y && !indirect.z,
                                "no lighting leaks through invalid receiver");
            readback->Unmap(0, nullptr);
            return;
        }
        const UINT center = frame.height / 2 * pitch + frame.width / 2 * 4;
        std::memcpy(&beautyRgb, bytes + center, sizeof(beautyRgb));
        std::memcpy(&directRgb, bytes + plane + center, sizeof(directRgb));
        beautyRgb &= 0xffffff;
        directRgb &= 0xffffff;
        const int background = layer.flags & MMS_DX12_LAYER_FLAG_HAS_ALPHA ? 0 : 255;
        for (auto offset : {0u, plane}) {
            Require(bytes[offset + 3] == background, "background coverage");
            if (!background) Require(!(bytes[offset] | bytes[offset + 1] | bytes[offset + 2]), "sky leaked into layer");
            Require(std::abs(int(bytes[offset + center + 3]) - alpha) <= 1, "surface coverage");
        }
        if (depth) {
            const auto z = [&](UINT i) { return *reinterpret_cast<const float*>(bytes + 2 * plane + i); };
            std::printf("slot %u center %.7f background %.7f\n", slot, z(center), z(0));
            Require(z(0) == 1 && std::abs(z(center) - expectedZ) < 1e-5f, "first-hit projection");
        }
        readback->Unmap(0, nullptr);
    };
    record(7, 9.f / 9.9f, 255);
    record(0, 9.f / 9.9f, 255);
    record(3, 9.f / 9.9f, 255);
    Require(plugin.renderer.accumulatedFrames == 2 && !plugin.renderer.slots.at(3).image, "converged reuse");
    plugin.preview = plugin.project;
    plugin.preview->layer.excludedModels.emplace_back(L"front", 0);
    InvalidatePreview(plugin);
    record(7, 9.5f / 9.9f, 255);
    plugin.preview->layer.excludedModels.emplace_back(L"back", 1);
    InvalidatePreview(plugin);
    record(0, 1.f, 0);
    plugin.preview->layer.blendMode = MMS_DX12_LAYER_BLEND_NORMAL;
    plugin.preview->layer.excludedModels.erase(plugin.preview->layer.excludedModels.begin());
    InvalidatePreview(plugin);
    record(0, -1.f, 64);
    plugin.preview->layer.transparentBackground = false;
    record(3, -1.f, 255);
    frame.isVideoExport = 1;
    project(XMMatrixOrthographicLH(2, 2, .1f, 10));
    plugin.project.render.denoisePasses = 1;
    plugin.project.layer.transparentBackground = false;
    record(7, .9f / 9.9f, 255, true);
    Require(plugin.renderer.slots.empty(), "retired slots");
    ++frame.deviceGeneration;
    frame.width = 12;
    plugin.defaultEnvironment = std::make_shared<EnvironmentImage>(EnvironmentImage{1, 1, {{2.f, 3.f, 4.f, 1.f}}});
    record(11, .9f / 9.9f, 255);

    // Keep the same slot, dimensions, revision and display settings. Switching
    // modes must invalidate the old history and replace both texture formats.
    auto& cfg = plugin.project.layer;
    cfg.showEnvironmentBackground = true;
    record(11, .9f / 9.9f, 255);
    cfg.lightingTakeover = true;
    cfg.publishDirectAov = false;
    record(11, .9f / 9.9f, 0); // translucent foreground
    Require(plugin.renderer.accumulatedFrames == 1, "lighting mode resets display history");
    cfg.excludedModels.emplace_back(L"front", 0);
    auto& back = plugin.project.materials[{L"back", 1, 0}];
    back.shadowStrength = .25f;
    back.indirectStrength = 2.f;
    materials[1].diffuse[0] = materials[1].diffuse[1] = materials[1].diffuse[2] = 0;
    frame.lightDirection[2] = 1.f;
    frame.lightColor[0] = frame.lightColor[1] = frame.lightColor[2] = .602f;
    plugin.project.render.lighting.exposure = .025f;
    ++frame.sceneRevision;
    for (uint32_t slot : {11u, 7u, 9u}) {
        record(slot, 1.9f / 9.9f, 1);
        Require(visibility.x == 1 && visibility.z == .25f && visibility.w == 2.f, "material lighting controls");
        Require(std::abs(indirect.x - 2.f) < .005f && std::abs(indirect.y - 3.f) < .005f &&
                std::abs(indirect.z - 4.f) < .005f,
                "HDR irradiance survives black receiver albedo and low exposure");
    }
    Require(!plugin.renderer.slots.at(9).image, "converged lighting cache");
    plugin.project.render.lighting.hdrBackground = .25f;
    record(9, 1.9f / 9.9f, 1);
    Require(std::abs(indirect.x - 2.f) < .005f && plugin.renderer.accumulatedFrames == 2,
            "changing the visible sky must not change converged irradiance");
    cfg.showEnvironmentBackground = false;
    plugin.project.render.lighting.hdrBackground = 1.f;
    // Replacing a panorama with the same dimensions must also invalidate converged lighting.
    plugin.project.environment.image = std::make_shared<EnvironmentImage>(EnvironmentImage{1, 1, {{.25f, .5f, 6.f, 0.f}}});
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1 && std::abs(indirect.x - .25f) < .005f &&
            std::abs(indirect.y - .5f) < .005f && std::abs(indirect.z - 6.f) < .005f,
            "export uses new project environment after convergence");
    plugin.project.environment = {};
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1 && std::abs(indirect.x - 2.f) < .005f &&
            std::abs(indirect.y - 3.f) < .005f && std::abs(indirect.z - 4.f) < .005f,
            "clearing project environment restores package lighting");
    record(9, 1.9f / 9.9f, 1);
    // Keep the same revision when requesting the direct lighting outputs.
    cfg.sceneDirect = true;
    frame.lightColor[0] = .602f;
    frame.lightColor[1] = .301f;
    frame.lightColor[2] = 0;
    plugin.project.render.lighting.sunIntensity = 2.f;
    record(9, 1.9f / 9.9f, 1);
    Require(std::abs(sun.x - 2) < .005f && std::abs(sun.y - 1) < .005f && !sun.z, "host key light on a black receiver");
    Require(plugin.renderer.accumulatedFrames == 1, "enabling extra lights resets converged lighting");
    Require(!lights.x && !lights.y && !lights.z, "host light or HDR environment leaked into extra lights");
    auto& light = plugin.project.lights.emplace_back();
    light.type = DirectionalLight;
    light.rotation = {0, 0, 0}; // Emission along +Z faces the receiver's -Z normal.
    light.color = {1.f, .25f, .125f};
    light.intensity = 4.f;
    ++frame.sceneRevision;
    for (uint32_t slot : {9u, 7u, 11u}) {
        record(slot, 1.9f / 9.9f, 1);
        Require(std::abs(lights.x - 4.f) < .005f && std::abs(lights.y - 1.f) < .005f &&
                std::abs(lights.z - .5f) < .005f, "unit diffuse lights independent of albedo, exposure and strengths");
        Require(std::abs(sun.x - 2) < .005f && std::abs(sun.y - 1) < .005f && !sun.z,
                "converged system key survives scene light changes");
        Require(visibility.z == .25f && visibility.w == 2.f && std::abs(indirect.x - 2.f) < .005f &&
                std::abs(indirect.y - 3.f) < .005f && std::abs(indirect.z - 4.f) < .005f,
                "extra lights changed the original takeover outputs");
    }
    cfg.sceneDirect = false;
    record(11, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1, "disabling extra lights resets converged lighting");
    cfg.sceneDirect = true;
    cfg.excludedModels.clear();
    ++frame.sceneRevision;
    record(11, .9f / 9.9f, 0); // A translucent foreground cannot receive the additional light.
    cfg.excludedModels.emplace_back(L"front", 0);
    light.enabled = false;
    ++frame.sceneRevision;
    record(11, 1.9f / 9.9f, 1);
    Require(!lights.x && !lights.y && !lights.z, "disabled directional light still present");
    record(7, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 2, "converged extra lights before jitter");
    frame.worldViewProjection[12] = 1.f;
    record(9, 1.f, 0);
    Require(!plugin.renderer.accumulatedFrames, "jitter must not use unjittered history");
    project(XMMatrixPerspectiveFovLH(XM_PIDIV2, 1, .1f, 10));
    ++frame.sceneRevision;
    record(9, 9.5f / 9.9f, 1);
    cfg.excludedModels.emplace_back(L"back", 1);
    ++frame.sceneRevision;
    record(9, 1.f, 0);
    plugin.project.lights.clear();
    frame.lightColor[0] = frame.lightColor[1] = 0;
    plugin.project.render.lighting.sunIntensity = 1.f;
    cfg.sceneDirect = false;

    // The front triangle is outside the camera's center but directly between
    // the back receiver and the oblique light. The camera cannot see the blocker here.
    project(XMMatrixOrthographicLH(2, 2, .1f, 10));
    const Vertex occluded[]{{.7f,-.8f,1}, {1.5f,.8f,1}, {2.3f,-.8f,1},
                            {-.8f,-.8f,2}, {0,.8f,2}, {.8f,-.8f,2}};
    auto blocker = upload(occluded);
    frame.vertices = blocker.Get();
    cfg.excludedModels.clear();
    materials[0].diffuse[3] = 1.f;
    frame.lightDirection[0] = -1.5f;
    ++frame.sceneRevision;
    record(9, 1.9f / 9.9f, 1);
    Require(visibility.x == 0, "ray-traced shadow from off-center occluder");

    // Red and green flat bands distinguish the actual Toon map from a
    // continuously darkened Lambert gradient or an ungraded additive fill.
    {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = 1;
        desc.Height = 16;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ComPtr<ID3D12Resource> ramp;
        Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                               nullptr, IID_PPV_ARGS(&ramp)));
        uint8_t texels[plane]{};
        for (unsigned y = 0; y < 16; ++y) {
            texels[y * pitch + (y < 8 ? 1 : 0)] = 255;
            texels[y * pitch + 3] = 255;
        }
        pendingTextures.emplace_back(ramp, upload(texels));
        capture.styles[1].toonRamp = ramp.Get();
        capture.shadows[0].flags = MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW;
        capture.shadows[1].flags = MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW;
        plugin.viewport.readMaterialStyles = [](void* context, const MmsDx12ViewportFrameV1*, MmsSpan* out) -> MmsResult {
            const auto& styles = static_cast<Capture*>(context)->styles;
            *out = {styles, 2, sizeof(styles[0]), 1};
            return MMS_OK;
        };
        plugin.viewport.readMaterialShadows = [](void* context, const MmsDx12ViewportFrameV1*, MmsSpan* out) -> MmsResult {
            const auto& shadows = static_cast<Capture*>(context)->shadows;
            *out = {shadows, 2, sizeof(shadows[0]), 1};
            return MMS_OK;
        };
        back.styles = UseToon;
        const auto saved = plugin.project.render;
        const auto savedFlags = materials[0].flags;
        materials[0].flags &= ~MMS_DX12_VIEWPORT_MATERIAL_ALPHA;
        plugin.project.render.lighting.exposure = 1;
        plugin.project.render.lighting.hdrLighting = 0;
        plugin.project.render.samplesPerPixel = 8;
        std::fill_n(frame.lightColor, 3, .602f);
        std::fill_n(materials[0].diffuse, 3, 0.f);
        std::fill_n(materials[1].diffuse, 3, 1.f);
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 1, false, .5f + .5f / std::sqrt(3.25f));
        Require(visibility.x == 0, "unshadowed Toon coordinate is independent of visibility");
        cfg.lightingTakeover = false;
        cfg.publishDirectAov = true;
        const auto dark = [](unsigned rgb) { return (rgb >> 16) > 150 && (rgb & 0xffff) == 0; };
        const auto lit = [](unsigned rgb) { return (rgb >> 8) > 150 && (rgb & 0xff00ff) == 0; };
        for (unsigned passes : {0u, 2u}) {
            plugin.project.render.denoisePasses = passes;
            ++frame.sceneRevision;
            record(9, 1.9f / 9.9f, 255);
            Require(dark(beautyRgb) && dark(directRgb), "shadow selects the painted dark band");
        }
        capture.shadows[1].flags = 0;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        Require(lit(beautyRgb) && lit(directRgb), "disabled self shadows retain Toon");
        const auto reference = beautyRgb;
        capture.shadows[1].flags = MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW;
        capture.shadows[0].flags = 0;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        Require(beautyRgb == reference, "opaque non-casting material leaves the Toon receiver unshadowed");
        frame.lightDirection[0] = -.25f;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        Require(beautyRgb == reference, "no Lambert gradient inside one painted band");
        frame.lightDirection[0] = -1.5f;
        capture.shadows[0].flags = MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW;
        auto& extra = plugin.project.lights.emplace_back();
        extra.type = DirectionalLight;
        extra.rotation = {0,0,0};
        extra.color = {1,1,1};
        extra.intensity = .25f;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        const auto unfilled = directRgb;
        Require(dark(unfilled) && beautyRgb == unfilled, "weak white fill stays within a flat dark band");
        extra.intensity = 2;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        const auto moderate = beautyRgb;
        Require(directRgb == unfilled && (moderate & 0xff00) && !(moderate & 255) &&
                (moderate >> 16) > ((moderate >> 8) & 255),
                "white fill must reach the second band while retaining the first");
        extra.intensity = 8;
        ++frame.sceneRevision;
        for (unsigned slot : {9u, 7u, 11u}) {
            record(slot, 1.9f / 9.9f, 255);
            Require(directRgb == unfilled && (beautyRgb & 0xff00) > (moderate & 0xff00) &&
                    (beautyRgb >> 16) > ((beautyRgb >> 8) & 255) && !(beautyRgb & 255),
                    "strong white fill progressively softens the shadow across reuse");
        }
        extra.color = {0,1,0};
        extra.intensity = 2;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        Require(directRgb == unfilled && (beautyRgb & 0xff00) && !(beautyRgb & 255) &&
                (beautyRgb >> 16) < (moderate >> 16) && (beautyRgb & 0xff00) < (moderate & 0xff00),
                "green fill moves the ramp by luminance and independently tints the shadow");
        extra.color = {0,0,1};
        extra.intensity = 8;
        for (unsigned passes : {0u, 2u}) {
            plugin.project.render.denoisePasses = passes;
            ++frame.sceneRevision;
            record(9, 1.9f / 9.9f, 255);
            Require(dark(directRgb) && beautyRgb > 0 && beautyRgb < directRgb && !(beautyRgb & 0xffff),
                    "low-luminance blue fill tints the first band without crossing the threshold");
        }
        plugin.project.lights.clear();
        plugin.project.render.lighting.hdrLighting = 1.f;
        ++frame.sceneRevision;
        record(9, 1.9f / 9.9f, 255);
        Require(directRgb == unfilled && (beautyRgb >> 16) > 0 && !(beautyRgb & 255),
                "HDR bounce retains the shadow and cannot add a channel absent from the ramp");
        plugin.viewport.readMaterialStyles = nullptr;
        plugin.viewport.readMaterialShadows = nullptr;
        capture.styles[1].toonRamp = nullptr;
        pendingTextures.clear();
        plugin.project.render = saved;
        materials[0].flags = savedFlags;
        back.styles = 0;
        cfg.lightingTakeover = true;
        cfg.publishDirectAov = false;
        std::fill_n(materials[0].diffuse, 3, 1.f);
        std::fill_n(materials[1].diffuse, 3, 0.f);
        std::fill_n(frame.lightColor, 3, 0.f);
    }

    // All three gaps hold a nearer, opaque carrier triangle. A sparse build
    // must neither see the carrier nor use it as a shadow caster.
    const Vertex sparseVertices[]{occluded[0], occluded[1], occluded[2],
                                  occluded[3], occluded[4], occluded[5],
                                  {-.8f,-.8f,.5f}, {0,.8f,.5f}, {.8f,-.8f,.5f}};
    const uint32_t sparseIndices[]{6,7,8, 0,1,2, 6,7,8, 3,4,5, 6,7,8};
    auto sparseVb = upload(sparseVertices), sparseIb = upload(sparseIndices);
    frame.vertices = sparseVb.Get();
    frame.indices = sparseIb.Get();
    frame.vertexCount = ARRAYSIZE(sparseVertices);
    frame.indexCount = ARRAYSIZE(sparseIndices);
    materials[0].firstIndex = 3;
    materials[1].firstIndex = 9;
    ++frame.sceneRevision;
    record(9, 1.9f / 9.9f, 1);
    Require(visibility.x == 0 && visibility.z == .25f && visibility.w == 2, "sparse material receiver and caster");
    frame.lightDirection[0] = 0;
    ++frame.sceneRevision;
    record(9, 1.9f / 9.9f, 1);
    Require(visibility.x == 1, "carrier does not cast shadow");
    const auto reject = [&](uint32_t first, uint32_t count) {
        Slot scratch;
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometry;
        auto bad = frame;
        MmsDx12ViewportMaterialV1 invalid[]{materials[0], materials[1]};
        invalid[1].firstIndex = first;
        invalid[1].indexCount = count;
        bad.materials = invalid;
        Require(!PrepareMaterials(device.Get(), bad, scratch, geometry, nullptr, nullptr, nullptr, nullptr,
                                  nullptr, backend != Backend::Dxr), "invalid sparse material accepted");
    };
    reject(0, 3); // unsorted
    reject(3, 3); // overlap
    reject(7, 3); // unaligned
    reject(9, 0);
    reject(9, 4);
    reject(12, 6);
    reject(UINT32_MAX, 3);
    reject(9, UINT32_MAX);

    // At integer raster coordinates, a sloped triangle hits z=2 exactly at
    // the center. A half-pixel origin mistake moves this well outside tolerance.
    const Vertex sloped[]{occluded[0], occluded[1], occluded[2],
                          {-.8f,-.8f,1.6f}, {0,.8f,2.f}, {.8f,-.8f,2.4f},
                          sparseVertices[6], sparseVertices[7], sparseVertices[8]};
    auto slopedVb = upload(sloped);
    frame.vertices = slopedVb.Get();
    plugin.project.render.samplesPerPixel = 8;
    ++frame.sceneRevision;
    // Even when adjacent subpixel depths differ by over 1%, every GI sample
    // must illuminate the same opaque receiver across accumulation and reuse.
    for (uint32_t slot : {9u, 11u, 7u}) {
        record(slot, 1.9f / 9.9f, 1);
        Require(visibility.x == 1 && indirect.x > 0, "multi-sample sloped receiver dropped or darkened");
    }
    plugin.project.render.samplesPerPixel = 1;
    frame.vertices = sparseVb.Get();
    ++frame.sceneRevision;
    cfg.lightingTakeover = false;
    cfg.sceneDirect = true; // This preference is inactive outside takeover.
    cfg.publishDirectAov = true;
    record(9, 1.9f / 9.9f, 255);
    Require(plugin.renderer.accumulatedFrames == 1, "restore display rendering");

    // The large white triangle behind the camera sees the light. The visible
    // receiver faces the other way, so its illumination must come from a bounce.
    const Vertex bounceVertices[]{{-1000,-1000,-1}, {0,1000,-1}, {1000,-1000,-1},
        vertices[3], vertices[4], vertices[5]};
    auto bounceVb = upload(bounceVertices);
    frame.vertices = bounceVb.Get();
    frame.indices = ib.Get();
    frame.vertexCount = frame.indexCount = 6;
    materials[0].firstIndex = 0;
    materials[1].firstIndex = 3;
    cfg.lightingTakeover = true;
    plugin.project.render.denoisePasses = 0;
    plugin.project.render.samplesPerPixel = 8;
    plugin.project.render.lighting.hdrLighting = 0;
    frame.lightDirection[2] = -1;
    frame.lightColor[0] = .602f;
    ++frame.sceneRevision;
    record(9, 1.9f / 9.9f, 1);
    Require(!sun.x && indirect.x > .25f && !indirect.y && !indirect.z, "MMS key contributes to indirect light");
    plugin.project.render.lighting.sunIntensity = 0;
    ++frame.sceneRevision;
    record(9, 1.9f / 9.9f, 1);
    Require(!indirect.x && !indirect.y && !indirect.z, "disabled key has no bounce");
    auto& fill = plugin.project.lights.emplace_back();
    fill.type = DirectionalLight;
    fill.rotation = {0, 180, 0};
    fill.color = {0, 1, 0};
    fill.intensity = 1;
    record(9, 1.9f / 9.9f, 1);
    Require(!lights.y && indirect.y > .25f, "scene light contributes to indirect light");
    plugin.project.lights.clear();
    const FxLight blue{{0,0,-1,0}, {0,0,1,0}};
    auto fxBuffer = upload(blue);
    frame.frameDataContext = fxBuffer.Get();
    frame.queryData = [](void* data, const char* id, void* out, unsigned size) -> MmsResult {
        if (std::strcmp(id, MMS_DX12_FRAME_DATA_LAYER) || size != sizeof(MmsDx12FrameLayerV1)) return MMS_E_NOT_FOUND;
        auto& layer = *static_cast<MmsDx12FrameLayerV1*>(out);
        if (std::strcmp(layer.name, "dxfx.lights")) return MMS_E_NOT_FOUND;
        layer.color = static_cast<ID3D12Resource*>(data);
        layer.width = 2;
        layer.height = 1;
        layer.colorFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
        layer.colorState = D3D12_RESOURCE_STATE_GENERIC_READ;
        layer.flags = MMS_DX12_LAYER_FLAG_LINEAR_COLOR;
        layer.blendMode = MMS_DX12_LAYER_BLEND_NONE;
        return MMS_OK;
    };
    record(9, 1.9f / 9.9f, 1);
    Require(indirect.z > .25f && !indirect.y && !lights.z, "FX emitter replaces stale bounce without double lighting");
    frame.queryData = nullptr;
    record(9, 1.9f / 9.9f, 1);
    Require(!indirect.z, "removed FX light invalidates history");

    // The wall at z=-1 is entirely behind the orthographic camera. Three
    // carrier gaps put it in tile 3 even though it is geometry 0 in the BLAS.
    const uint32_t wallIndices[]{3,4,5, 3,4,5, 3,4,5, 0,1,2, 3,4,5};
    auto wallIb = upload(wallIndices);
    frame.indices = wallIb.Get();
    frame.indexCount = ARRAYSIZE(wallIndices);
    materials[0].firstIndex = 9;
    materials[1].firstIndex = 12;
    ++frame.sceneRevision;
    cfg.sceneDirect = false;
    struct Inputs {
        MmsDx12FrameLayerV1 atlas{};
        ID3D12Resource* lights = nullptr;
        ComPtr<ID3D12Resource> paths;
    } inputs;
    auto& atlas = inputs.atlas;
    atlas.h = Header<MmsDx12FrameLayerV1>();
    strcpy_s(atlas.name, "dxfx.radianceAtlas");
    atlas.flags = MMS_DX12_LAYER_FLAG_LINEAR_COLOR;
    atlas.blendMode = MMS_DX12_LAYER_BLEND_NONE;
    atlas.colorFormat = irradianceFormat;
    atlas.colorState = shaderRead;
    frame.frameDataContext = &inputs;
    frame.queryData = [](void* data, const char* id, void* out, unsigned size) -> MmsResult {
        if (std::strcmp(id, MMS_DX12_FRAME_DATA_LAYER) || size != sizeof(MmsDx12FrameLayerV1)) return MMS_E_NOT_FOUND;
        const auto& input = *static_cast<Inputs*>(data);
        auto& layer = *static_cast<MmsDx12FrameLayerV1*>(out);
        if (!std::strcmp(layer.name, "dxfx.radianceAtlas")) {
            layer = input.atlas;
        } else if ((!std::strcmp(layer.name, "dxfx.lights") && input.lights) ||
                   (!std::strcmp(layer.name, "dxfx.paths") && input.paths)) {
            layer.color = !std::strcmp(layer.name, "dxfx.paths") ? input.paths.Get() : input.lights;
            layer.width = 2;
            layer.height = 1;
            layer.colorFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
            layer.colorState = D3D12_RESOURCE_STATE_GENERIC_READ;
            layer.flags = MMS_DX12_LAYER_FLAG_LINEAR_COLOR;
            layer.blendMode = MMS_DX12_LAYER_BLEND_NONE;
        } else return MMS_E_NOT_FOUND;
        return MMS_OK;
    };
    const auto shadeWall = [&](XMFLOAT4 color, int revision, UINT wall = 3, UINT edge = 4,
                               bool gradient = false) {
        pendingTextures.clear();
        atlas.width = 2 * edge;
        atlas.height = 3 * edge;
        atlas.order = revision;
        uint8_t pixels[plane]{};
        Require(edge && edge <= 4 && wall < 6, "atlas fixture dimensions");
        for (UINT y = 0; y < atlas.height; ++y) for (UINT x = 0; x < atlas.width; ++x) {
            const UINT triangle = (y / edge) * 2 + x / edge;
            const UINT u = x % edge, v = y % edge;
            XMFLOAT4 texel{0,0,0,1};
            if (triangle == wall) texel = gradient ? XMFLOAT4{float(u), float(v), 0, 1} : color;
            if (u + v >= edge) texel = {10,0,0,1}; // poison the unused half of each tile
            DirectX::PackedVector::XMHALF4 half;
            DirectX::PackedVector::XMStoreHalf4(&half, XMLoadFloat4(&texel));
            std::memcpy(pixels + y * pitch + x * sizeof(half), &half, sizeof(half));
        }
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = atlas.width;
        desc.Height = atlas.height;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Format = atlas.colorFormat;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ComPtr<ID3D12Resource> resource;
        Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                               nullptr, IID_PPV_ARGS(&resource)));
        pendingTextures.emplace_back(resource, upload(pixels));
        atlas.color = resource.Get();
    };
    shadeWall({0,0,2,1}, 1);
    record(9, 1.9f / 9.9f, 1);
    Require(indirect.z == 2 && !indirect.x && !indirect.y, "camera-invisible FX wall behind sparse ranges");
    // Identical content in new textures and a different slot can still accumulate.
    shadeWall({0,0,2,1}, 1);
    record(7, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 2 && indirect.z == 2, "stable FX accumulates across slots");
    shadeWall({0,1,0,1}, 2);
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1 && indirect.y == 1 && !indirect.z,
            "FX revision replaces converged radiance at unchanged pose");
    // Around the center of this very large wall the barycentrics are (.5,.25).
    // The corresponding fractional grid coordinate is (1.75,.625).
    shadeWall({}, 0, 3, 4, true);
    record(9, 1.9f / 9.9f, 1);
    Require(!plugin.renderer.accumulatedFrames && std::abs(indirect.x - 1.75f) < .05f &&
            std::abs(indirect.y - .625f) < .05f && !indirect.z, "barycentric FX atlas interpolation");
    shadeWall({1,1,1,0}, 0);
    record(9, 1.9f / 9.9f, 1);
    Require(!indirect.x && !indirect.y && !indirect.z, "zero-alpha FX pixel must not leak light");

    project(XMMatrixLookAtLH(XMVectorSet(1.2f,0,.4f,1), XMVectorSet(0,0,2,1), XMVectorSet(0,1,0,0)) *
            XMMatrixPerspectiveFovLH(XM_PIDIV2, 1, .1f, 10));
    ++frame.sceneRevision;
    shadeWall({0,0,2,1}, 0, 3, 1);
    record(9, 9.5f / 9.9f, 1);
    Require(indirect.z == 2 && !indirect.x && !indirect.y, "same bounce after orbit and one-texel tiles");
    auto tooMany = frame;
    tooMany.indexCount = 7 * 3;
    Require(!ReadFxRadiance(tooMany).color, "undersized atlas rejected");
    cfg.excludedModels.emplace_back(L"front", 0);
    ++frame.sceneRevision;
    record(9, 9.5f / 9.9f, 1);
    Require(!indirect.x && !indirect.y && !indirect.z, "excluded wall cannot reflect even with a valid tile");
    cfg.excludedModels.clear();

    // A black screen at z=.15 completely hides the sloping blue wall from
    // the camera. Both triangles occupy the same draw, the wall is primitive 1.
    const Vertex room[]{{.001f,-20,.15f}, {.001f,20,.15f}, {5,0,.15f},
                        {.1f,-8,2.08f,-2,0,-1}, {.1f,8,2.08f,-2,0,-1}, {1.05f,0,.18f,-2,0,-1},
                        vertices[3], vertices[4], vertices[5]};
    const uint32_t roomIndices[]{0,1,2, 3,4,5, 6,7,8};
    auto roomVb = upload(room), roomIb = upload(roomIndices);
    frame.vertices = roomVb.Get();
    frame.indices = roomIb.Get();
    frame.vertexCount = frame.indexCount = ARRAYSIZE(roomIndices);
    materials[0].firstIndex = 0;
    materials[0].indexCount = 6;
    materials[1].firstIndex = 6;
    project(XMMatrixOrthographicLH(2, 2, .1f, 10));
    ++frame.sceneRevision;
    shadeWall({0,0,2,1}, 0, 1);
    record(9, 1.9f / 9.9f, 1);
    Require(indirect.z > .1f && !indirect.x && !indirect.y, "camera-occluded FX triangle still lights receiver");
    const auto blueBounce = indirect.z;
    materials[0].firstIndex = 3;
    materials[0].indexCount = 3;
    ++frame.sceneRevision;
    record(9, 1.9f / 9.9f, 1);
    Require(indirect.z == blueBounce && !indirect.x && !indirect.y, "uncovering wall leaves bounce unchanged");
    cfg.sceneDirect = true;
    plugin.project.render.lighting.sunIntensity = 1;
    frame.lightDirection[2] = 1;
    const FxLight red{{0,0,1,0}, {1,0,0,0}};
    auto redBuffer = upload(red);
    inputs.lights = redBuffer.Get();
    auto& green = plugin.project.lights.emplace_back();
    green.type = DirectionalLight;
    green.rotation = {0,0,0};
    green.color = {0,1,0};
    green.intensity = 1;
    record(9, 1.9f / 9.9f, 1);
    Require(!indirect.x && indirect.y > 0 && indirect.z == blueBounce,
            "FX result replaces key and named FX lights while keeping scene lights");
    plugin.project.lights.clear();
    ++atlas.width;
    record(7, 1.9f / 9.9f, 1);
    Require(indirect.x > 0 && !indirect.y && !indirect.z, "mismatched atlas restores analytic lights");

    // A tiny patch behind the camera covers the exact mirror ray but almost
    // none of the diffuse hemisphere. A filtered GI copy would lose the patch.
    const Vertex mirrorScene[]{{-.01f,-.01f,-1}, {0,.01f,-1}, {.01f,-.01f,-1},
                               vertices[3], vertices[4], vertices[5]};
    auto mirrorVb = upload(mirrorScene);
    frame.vertices = mirrorVb.Get();
    frame.vertexCount = ARRAYSIZE(mirrorScene);
    frame.indices = wallIb.Get();
    frame.indexCount = ARRAYSIZE(wallIndices);
    materials[0].firstIndex = 9;
    materials[1].firstIndex = 12;
    cfg.sceneDirect = false;
    inputs.lights = nullptr;
    plugin.project.render.denoisePasses = 2;
    plugin.project.render.lighting.sunIntensity = 0;
    ++frame.sceneRevision;
    const auto requestPaths = [&](uint32_t first, uint32_t count, uint32_t flags, float roughness = .5f) {
        inputs.paths = upload(FxPath{first, count, flags, 0, roughness, 1.5f, .05f, 0});
    };
    requestPaths(12, 3, 1);
    expectPaths = true;
    shadeWall({0,0,2,1}, 3);
    for (UINT slot : {9u, 7u, 13u}) {
        record(slot, 1.9f / 9.9f, 1);
        Require(reflection.w == 1 && !reflection.x && !reflection.y && reflection.z == 2 && indirect.z < 1 &&
                !transmission.w, "sharp off-camera mirror path independent of denoised GI");
    }
    Require(plugin.renderer.accumulatedFrames == 2 && !plugin.renderer.slots.at(13).image,
            "reuse converged FX paths in a fresh slot");
    shadeWall({3,0,0,1}, 4);
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1 && reflection.w == 1 && reflection.x == 3 &&
            !reflection.y && !reflection.z, "FX atlas change invalidates a converged mirror");
    shadeWall({0,0,0,1}, 5);
    record(7, 1.9f / 9.9f, 1);
    Require(reflection.w == 1 && !reflection.x && !reflection.y && !reflection.z, "valid black mirror hit");
    record(9, 1.9f / 9.9f, 1);
    requestPaths(9, 3, 1);
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1 && !reflection.w && !transmission.w,
            "moving path assignment to the invisible material invalidates history");
    expectPaths = false;
    requestPaths(12, 6, 1);
    record(9, 1.9f / 9.9f, 1); // Mismatched range must not bind to a neighboring material.
    requestPaths(12, 3, 10);
    record(9, 1.9f / 9.9f, 1); // Direct-only requests are inactive in indirect-only mode.

    // A second triangle of the receiver is the exit interface, not the
    // transmitted image. The red triangle beyond it is hidden from the camera.
    const Vertex glassScene[]{{-.8f,-.8f,4}, {0,.8f,4}, {.8f,-.8f,4},
        vertices[3], vertices[4], vertices[5], {-.8f,-.8f,2.5f}, {0,.8f,2.5f}, {.8f,-.8f,2.5f}};
    const uint32_t glassIndices[]{3,4,5, 3,4,5, 3,4,5, 0,1,2, 3,4,5, 6,7,8};
    auto glassVb = upload(glassScene), glassIb = upload(glassIndices);
    frame.vertices = glassVb.Get();
    frame.vertexCount = ARRAYSIZE(glassScene);
    frame.indices = glassIb.Get();
    frame.indexCount = ARRAYSIZE(glassIndices);
    materials[1].indexCount = 6;
    ++frame.sceneRevision;
    requestPaths(12, 6, 5);
    expectPaths = true;
    shadeWall({2,0,0,1}, 6);
    plugin.project.render.lighting.hdrLighting = 1;
    record(9, 1.9f / 9.9f, 1);
    Require(transmission.w == 1 && transmission.x == 2 && !transmission.y && !transmission.z &&
            reflection.w == 1 && reflection.x == 2 && reflection.y == 3 && reflection.z == 4,
            "transmission through both interfaces and reflection into HDR");
    plugin.defaultEnvironment.reset();
    ++frame.sceneRevision;
    record(7, 1.9f / 9.9f, 1);
    Require(!reflection.w && transmission.w == 1 && transmission.x == 2, "miss without HDR falls back to FX");

    // A single sheet and a single axis-aligned light give a known unit GGX
    // value. Neither the red MMS key nor the named blue FX lamp may enter it.
    materials[1].indexCount = 3;
    cfg.excludedModels.emplace_back(L"front", 0);
    cfg.sceneDirect = true;
    inputs.lights = fxBuffer.Get();
    plugin.project.render.lighting.sunIntensity = 1;
    auto& lamp = plugin.project.lights.emplace_back();
    lamp.type = DirectionalLight;
    lamp.rotation = {0,0,0};
    lamp.color = {0,1,0};
    lamp.intensity = 1;
    ++frame.sceneRevision;
    requestPaths(12, 3, 10);
    for (UINT slot : {9u, 7u, 11u}) {
        record(slot, 1.9f / 9.9f, 1);
        Require(!reflection.w && !transmission.w && specular.w == 1 && !specular.x && specular.y == 4 &&
                !specular.z && backlight.w == 1 && !backlight.x && !backlight.y && !backlight.z,
                "front lamp contributes only its own unit specular response");
    }
    requestPaths(12, 3, 10, 1);
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1 && specular.y == .25f && lights.y == 1,
            "roughness resets converged specular without changing diffuse");
    lamp.rotation = {0,180,0};
    record(9, 1.9f / 9.9f, 1);
    Require(specular.w == 1 && !specular.x && !specular.y && !specular.z &&
            backlight.w == 1 && !backlight.x && backlight.y == 1 && !backlight.z,
            "back lamp reaches the reverse side of the thin sheet");
    inputs.paths.Reset();
    expectPaths = false;
    record(9, 1.9f / 9.9f, 1);
    Require(plugin.renderer.accumulatedFrames == 1, "removed FX input drops the extra outputs and their history");
}
}

int main(int argc, char** argv) try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestCatalogOnly();
    if (argc == 1) Run(Backend::Warp);
    else if (argc == 2 && !std::strcmp(argv[1], "--dxr")) Run(Backend::Dxr);
    else if (argc == 2 && !std::strcmp(argv[1], "--compute")) Run(Backend::Compute);
    else throw std::runtime_error("usage: MmsPathTracingLayerTests [--dxr|--compute]");
    return 0;
} catch (HRESULT result) {
    std::fprintf(stderr, "D3D failure 0x%08lx\n", result);
    return 1;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
