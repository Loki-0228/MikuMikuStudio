// MAINTENANCE: regression-keep; --hardware is optional real-device coverage.
// No full application startup, plugins, global input, visible parent window,
// or automatic processor calibration. Native Validate checks GPU indices;
// independent single/two-layer pixels also detect a self-consistent old sorter.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <MinHook.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "../src/render/classic_texture_mips.hpp"
#include "../src/plugins/scene_history.hpp"
#include "../src/plugins/scene_store.hpp"
#include "../src/plugins/dx12_postprocess_host.hpp"
#include "../sdk/mms/include/mms/dx12_deformer.h"
#include "../sdk/mms/include/mms/dx12_material.h"
#include "../sdk/mms/include/mms/dx12_viewport.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/d3d12_views.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/d3d12_skinning.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/model_alpha_pass.hpp"
#include "mikumikustudio/model_vertex_cache.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_scale.hpp"
#include "mikumikustudio/view_options.hpp"
#include "mikumikustudio/viewport_bounds.hpp"
#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
#include "viewport_model_pose_checks.inc"
#endif
#include "../src/render/d3d12_index_history.hpp"
#include "../src/render/d3d12_shadow_bounds_history.hpp"
#include "../src/render/d3d12_transparent_order.hpp"
#include "../src/render/d3d12_vertex_history.hpp"

#ifndef MMD_ENABLE_DX12
#error The test target must define MMD_ENABLE_DX12 to match mikumikustudio_core.
#endif

using namespace mikumikustudio;
namespace mikumikustudio { bool UpdateModelVertexBuffersCpu(MMDApp*, unsigned char*, const float[16]); }
// Match the host's adapter preference so hybrid systems can exercise DXR.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 1;
}
namespace fs = std::filesystem;
namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
void Hr(HRESULT result, const char* message) { Check(SUCCEEDED(result), message); }
template<class T> void Release(T*& object) { if (object) { object->Release(); object = nullptr; } }

void DefaultDesktop() {
    wchar_t name[128]{}; DWORD required = 0;
    Check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
        name, sizeof name, &required) && !_wcsicmp(name, L"Default"), "requires inherited Default desktop");
    Check(!GetModuleHandleW(L"MMEffect.dll"), "fixture cannot run with third-party MME loaded");
    Check(_putenv_s("MIKUMIKUSTUDIO_TRACE_FILE", "") == 0, "disable inherited CRT trace output");
    SetLastError(ERROR_SUCCESS);
    const BOOL cleared = SetEnvironmentVariableW(L"MIKUMIKUSTUDIO_TRACE_FILE", nullptr);
    Check(cleared || GetLastError() == ERROR_ENVVAR_NOT_FOUND, "disable inherited Win32 trace output");
}

struct Host {
    static constexpr UINT width = 800, height = 600;
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    std::unique_ptr<D3DRenderer> renderer = std::make_unique<D3DRenderer>();
    MMDApp* previous = g_Block;
    HWND window = nullptr;
    IDirect3D9* factory = nullptr;
    IDirect3DDevice9* device = nullptr;
    D3DMATRIX identity{};
    std::shared_ptr<const D3D12SceneLease> retainedImage;
    std::vector<std::uint8_t> capturedPixels;
    Host() {
        new (&app->state) MMDAppState{};
        identity._11 = identity._22 = identity._33 = identity._44 = 1;
        window = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"MMS native sort policy test",
            WS_POPUP, 0, 0, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(window != nullptr, "create self-owned hidden parent");
        app->MainWindow() = window; app->Renderer() = nullptr;
        app->ViewportRect() = {0, 0, width, height};
        app->RenderWidth() = width;
        app->RenderHeight() = height;
        app->viewportRender.automatic = true; app->viewportRender.percent = 100;
        app->state.blackBackgroundEnabled = 1;
        app->LightDirection()[2] = -1;
        app->SceneLight().Ambient = {1, 1, 1, 1};
        app->CameraDistance() = -2; app->CameraFov() = 30;
        g_Block = app.get();
    }
    ~Host() {
        EnableD3D12Native(false); ShutdownD3D12Native();
        app->ModelSlot(0) = nullptr; app->Renderer() = nullptr;
        renderer->device = nullptr; renderer->d3d9 = nullptr;
        Release(device); Release(factory);
        if (window) DestroyWindow(window);
        g_Block = previous;
    }
    const float* World() const { return reinterpret_cast<const float*>(&identity); }
    HWND Child() const { return FindWindowExW(window, nullptr, L"MmdNativeD3D12Viewport", nullptr); }
};

void Hidden(const Host& host) {
    Check(!IsWindowVisible(host.window), "owned parent remains hidden");
    bool visible = false;
    EnumChildWindows(host.window, [](HWND child, LPARAM raw)->BOOL {
        if (IsWindowVisible(child)) *reinterpret_cast<bool*>(raw) = true;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&visible));
    Check(!visible, "native children of the hidden parent remain invisible");
}

struct SettingsSnapshot {
    TransparentSortPrecision precision;
    bool cross;
    std::uint8_t modified;
    std::uint64_t revision, generation;
    explicit SettingsSnapshot(const MMDApp& app)
        : precision(app.TransparentMaterialSortPrecision()), cross(app.TransparentSortCrossObjects()),
          modified(app.SceneModified()), revision(app.SceneRevision()), generation(app.SceneGeneration()) {}
    void Verify(const MMDApp& app) const {
        Check(app.TransparentMaterialSortPrecision() == precision && app.TransparentSortCrossObjects() == cross,
              "renderer preserves requested transparency settings");
        Check(app.SceneModified() == modified && app.SceneRevision() == revision && app.SceneGeneration() == generation,
              "rendering does not edit the project");
    }
};

// Count the real initialization-only policy query, without substituting its
// result or stubbing RenderD3D12Native. The gate must run before this query.
struct InitializationProbe {
    using Function = decltype(&processor::ActualRenderer);
    inline static InitializationProbe* active = nullptr;
    Function original = nullptr;
    DWORD thread = GetCurrentThreadId();
    unsigned calls = 0;
    bool armed = false;
    InitializationProbe() {
        Check(MH_Initialize() == MH_OK, "initialize test hook library");
        Check(MH_CreateHook(reinterpret_cast<void*>(&processor::ActualRenderer), reinterpret_cast<void*>(&Query),
            reinterpret_cast<void**>(&original)) == MH_OK, "observe real native initialization query");
        active = this;
        Check(MH_EnableHook(reinterpret_cast<void*>(&processor::ActualRenderer)) == MH_OK, "enable initialization observer");
    }
    ~InitializationProbe() {
        MH_DisableHook(reinterpret_cast<void*>(&processor::ActualRenderer));
        MH_RemoveHook(reinterpret_cast<void*>(&processor::ActualRenderer));
        active = nullptr; MH_Uninitialize();
    }
    static const processor::ResolvedInfo& Query() {
        auto& self = *active;
        if (self.armed && GetCurrentThreadId() == self.thread) ++self.calls;
        return self.original();
    }
};

void AlphaRangeChecks() {
    using dx12_detail::AlphaRange;
    using dx12_detail::AlphaRun;
    using dx12_detail::MergeAlphaRanges;
    using Tier = TransparentSortPrecision;
    using Runs = std::vector<AlphaRun>;
    const std::vector<AlphaRange> ranges{{7,1,90,9}, {9,1,240,9}, {10,1,300,3}};
    const float depths[]{9,6,2, 8,7,4, 6};
    Check(MergeAlphaRanges(ranges, nullptr, Tier::Off, true) == Runs{{7,90,9}, {9,240,9}, {10,300,3}},
          "Off preserves authored ranges without reading depths");
    const std::vector<AlphaRange> objects{{10,1,24,6}, {11,1,33,3}, {16,2,54,6}, {18,2,66,3}};
    const float separate[]{9,1, 7, 12,4, 8};
    const float equal[]{3,3, 3,3,3, 3};
    for (auto tier : {Tier::Low, Tier::Standard, Tier::High, Tier::Maximum}) {
        Check(MergeAlphaRanges(ranges, depths, tier, false) ==
              Runs{{7,90,3}, {9,240,6}, {7,93,3}, {10,300,3}, {9,246,3}, {7,96,3}},
              "interleaved materials retain index offsets, compact adjacent faces and break ties by draw");
        Check(MergeAlphaRanges(objects, separate, tier, false) ==
              Runs{{10,24,3}, {11,33,3}, {10,27,3}, {16,54,3}, {18,66,3}, {16,57,3}},
              "per-object sorting preserves object order and advances packed depths");
        Check(MergeAlphaRanges(objects, separate, tier, true) ==
              Runs{{16,54,3}, {10,24,3}, {18,66,3}, {11,33,3}, {16,57,3}, {10,27,3}},
              "cross-object sorting merges all ranges in camera depth order");
        Check(MergeAlphaRanges(objects, equal, tier, true) == Runs{{10,24,6}, {11,33,3}, {16,54,6}, {18,66,3}},
              "a flat depth span preserves the original draw order");
    }
    // A span of 256 gives bucket widths of 16, 4 and 1 respectively.
    const std::vector<AlphaRange> close{{2,4,3,6}, {3,4,12,3}, {4,4,24,3}, {5,4,48,3}, {6,4,54,3}};
    const float fine[]{256,0, 32, 32.5f, 34, 40};
    const auto order = [&](Tier tier) {
        std::vector<unsigned> draws;
        for (const auto& run : MergeAlphaRanges(close, fine, tier, false)) draws.push_back(run.draw);
        return draws;
    };
    Check(order(Tier::Low) == std::vector<unsigned>{2,3,4,5,6,2}, "low keeps one stable bucket");
    Check(order(Tier::Standard) == std::vector<unsigned>{2,6,3,4,5,2}, "standard separates depth 40");
    Check(order(Tier::High) == std::vector<unsigned>{2,6,5,3,4,2}, "high also separates depth 34");
    Check(order(Tier::Maximum) == std::vector<unsigned>{2,6,5,4,3,2}, "maximum compares exact face depths");
}

void RouteChecks(Host& host) {
    processor::ResetForTesting();
    Check(host.app->Renderer() == nullptr && host.Child() == nullptr, "routing fixture has no renderer or native child");
    InitializationProbe probe;
    host.app->RecordingWindow() = host.window;
    EnableD3D12Native(true);
    for (auto precision : {TransparentSortPrecision::Off, TransparentSortPrecision::Low,
                           TransparentSortPrecision::Standard, TransparentSortPrecision::High,
                           TransparentSortPrecision::Maximum}) {
        host.app->TransparentMaterialSortPrecision() = precision;
        const SettingsSnapshot before(*host.app);
        probe.calls = 0;
        probe.armed = true;
        const bool rendered = RenderD3D12Native(host.app.get(), host.World());
        probe.armed = false;
        Check(!rendered && probe.calls == 0 && host.Child() == nullptr,
              "unsupported recording mode precedes native initialization");
        Check(std::strstr(D3D12NativeStatus(), "recording/floating/fullscreen") != nullptr,
              "recording fallback preserves the actual admission reason for every sorting setting");
        before.Verify(*host.app);
    }
    host.app->RecordingWindow() = nullptr;
    EnableD3D12Native(false);
    Hidden(host);
    std::puts("PASS route-before-initialization (no graphics device created)");
}

struct Geometry {
    std::unique_ptr<mdl::ModelRecord> record = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::PmdVertex, 12> vertices{};
    std::array<mdl::BoneRecord, 1> bones{};
    std::array<mdl::ModelMaterialRecord, 1> materials{};
    std::array<WORD, 12> indices{};
    Host& host;
    explicit Geometry(Host& owner) : host(owner) {
        std::memcpy(bones[0].matInit, &host.identity, 64);
        const unsigned nearIds[] = {9, 2, 7}, farIds[] = {10, 3, 8};
        for (unsigned face = 0; face < 2; ++face) for (unsigned c = 0; c < 3; ++c) {
            auto& vertex = vertices[(face ? farIds : nearIds)[c]];
            vertex.position[0] = c == 0 ? -.8f : c == 1 ? 0.f : .8f;
            vertex.position[1] = c == 1 ? .8f : -.8f;
            vertex.position[2] = face ? .8f : .2f;
            vertex.normal[2] = -1; vertex.weightPercent = 100; vertex.edgeDisabled = 1;
        }
        for (auto& vertex : vertices) { vertex.weightPercent = 100; vertex.edgeDisabled = 1; }
        auto& material = materials[0];
        std::fill_n(material.diffuse, 4, 1.f); material.diffuse[3] = .5f;
        std::fill_n(material.ambient, 3, 1.f); material.toonReference = 0xff;
        record->rawVertices = vertices.data(); record->boneTable = bones.data();
        record->materials = materials.data(); record->indices = indices.data();
        record->vertexCount = unsigned(vertices.size()); record->boneCount = 1;
        record->materialCount = 1; record->loadComplete = 1; record->comboSelIndex = 0;
        host.app->ModelSlot(0) = reinterpret_cast<unsigned char*>(record.get());
        Set(false, false);
    }
    ~Geometry() {
        ShutdownD3D12Native(); host.app->ModelSlot(0) = nullptr;
        model_vertex_cache::Forget(reinterpret_cast<unsigned char*>(record.get()));
    }
    void Set(bool two, bool farFirst) {
        const unsigned nearIds[] = {9, 2, 7}, farIds[] = {10, 3, 8};
        for (unsigned face = 0; face < 2; ++face) for (unsigned c = 0; c < 3; ++c) {
            indices[(face * 3 + c) * 2] = WORD((bool(face) != farFirst ? farIds : nearIds)[c]);
            indices[(face * 3 + c) * 2 + 1] = 0x5a5a;
        }
        record->indexCount = two ? 6 : 3; materials[0].faceVertexCount = record->indexCount;
    }
};

DWORD ReadPixel(const fs::path& path, double x, double y) {
    std::ifstream stream(path, std::ios::binary);
    BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
    stream.read(reinterpret_cast<char*>(&file), sizeof file);
    stream.read(reinterpret_cast<char*>(&info), sizeof info);
    Check(bool(stream) && file.bfType == 0x4d42 && info.biWidth > 0 && info.biWidth <= LONG(Host::width) &&
        info.biHeight < 0 && info.biHeight >= -LONG(Host::height) &&
        info.biBitCount == 32 && info.biCompression == BI_RGB, "native capture has the owned expected BMP shape");
    Check(x >= 0 && x < 1 && y >= 0 && y < 1, "pixel lies in the native capture");
    const auto index = std::streamoff(-info.biHeight * y) * info.biWidth + std::streamoff(info.biWidth * x);
    stream.seekg(std::streamoff(file.bfOffBits) + index * 4);
    DWORD pixel = 0; stream.read(reinterpret_cast<char*>(&pixel), sizeof pixel);
    Check(bool(stream), "read the actual native pixel");
    return pixel;
}

DWORD Capture(Host& host, const fs::path& destination) {
    Check(!fs::exists(destination), "capture never overwrites an existing file");
    const SettingsSnapshot before(*host.app);
    const bool rendered = RenderD3D12Native(host.app.get(), host.World());
    std::printf("native frame=%ls rendered=%d status=%s\n", destination.filename().c_str(), rendered, D3D12NativeStatus());
    Check(rendered && std::strcmp(D3D12NativeStatus(), "D3D12 native active") == 0,
          "matched hardware renders a real native frame without fallback");
    Check(WaitD3D12Native(), "real native queue completes");
    Check(ValidateD3D12Native(destination.c_str()), "real GPU indices validate and native frame is captured");
    before.Verify(*host.app); Hidden(host);
    Check(host.Child() != nullptr, "successful native frame owns a child viewport");
    return ReadPixel(destination, .5, .5);
}

#include "d3d12_shadow_bounds_checks.inc"
#include "d3d12_zplot_checks.inc"
#include "d3d12_antialias_checks.inc"
#include "d3d12_layer_checks.inc"
#include "d3d12_view_alpha_checks.inc"
#include "d3d12_view_shadow_checks.inc"

void SphereUvChecks(Host& host, const fs::path& output) {
    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
    Hr(host.device->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr),
       "create PMX sphere texture");
    D3DLOCKED_RECT lock{};
    Hr(texture->LockRect(0, &lock, nullptr, 0), "lock PMX sphere texture");
    const DWORD texels[2][2] = {{0xffff0000u, 0xff00ff00u}, {0xff0000ffu, 0xffffff00u}};
    for (int y = 0; y < 2; ++y)
        std::memcpy(static_cast<char*>(lock.pBits) + y * lock.Pitch, texels[y], sizeof texels[y]);
    Hr(texture->UnlockRect(0), "unlock PMX sphere texture");
    auto& entry = host.renderer->resourcePool[0];
    struct Restore {
        ResourcePoolEntry& slot;
        ResourcePoolEntry saved;
        ~Restore() { slot = saved; }
    } restore{entry, entry};
    mdl::PmxVertex vertices[3]{};
    std::uint32_t indices[3]{0, 1, 2};
    mdl::MaterialMorphPool base{}, add{}, mul{};
    std::fill_n(mul.channels.textureTint, 4, 1.f);
    std::fill_n(mul.channels.sphereTint, 4, 1.f);
    std::fill_n(mul.channels.toonTint, 4, 1.f);
    Geometry geometry(host);
    // Sample three different texel centers with the normal, extra UV and base UV.
    for (unsigned i = 0; i < 3; ++i) {
        auto& v = vertices[i];
        std::copy_n(geometry.vertices[geometry.indices[2 * i]].position, 3, v.position);
        v.weightType = mdl::PmxWeightType::bdef1;
        v.normal[0] = v.normal[1] = .5f;
        v.normal[2] = -std::sqrt(.5f);
        v.additionalUvByComponent[0][0] = .25f;
        v.additionalUvByComponent[1][0] = .75f;
        v.uv[0] = v.uv[1] = .75f;
    }
    auto& model = *geometry.record;
    model.physicsMode = 2;
    model.rawVertices = nullptr;
    model.pmxVertices = vertices;
    model.vertexCount = 3;
    model.pmxVertexIndexSize = 4;
    model.indices = indices;
    model.pmxAdditionalUvCount = 1;
    model.materialMorphPools = {&base, &add, &mul};
    auto& material = geometry.materials[0];
    material.diffuse[3] = 1.f;
    wcscpy_s(material.spherePath, L"owned-sphere");
    entry = {material.spherePath, texture.Get(), 0};
    CacheTextureColorAndAlpha(texture.Get(), reinterpret_cast<unsigned char*>(&entry.tag));
    const auto sample = [&](std::uint8_t mode, const wchar_t* name, DWORD expected) {
        material.sphereMode = mode;
        const DWORD pixel = Capture(host, output / name);
        std::printf("PMX sphere %ls RGB=%06x expected=%06x\n", name, unsigned(pixel & 0xffffff), unsigned(expected));
        for (unsigned shift : {0u, 8u, 16u})
            Check(std::abs(int((pixel >> shift) & 255) - int((expected >> shift) & 255)) <= 2,
                  "PMX sphere samples the expected normal or first additional UV texel");
    };
    sample(1, L"sphere-normal.bmp", 0x00ff00);
    sample(3, L"sphere-extra-uv.bmp", 0x0000ff);
    std::puts("PASS DX12 PMX sphere normal and first additional UV sampling");
}

template<class Payload>
bool MaterialInputsMatch(const Payload& draw, bool projected = false) {
    if (draw.gpu.materialTextures[0].resource != draw.material.diffuseTexture) return false;
    for (const auto& input : draw.gpu.materialTextures) {
        if (input.componentMapping || (projected && input.resource)) return false;
        if (input.format != (input.resource ? input.resource->GetDesc().Format : DXGI_FORMAT_UNKNOWN)) return false;
    }
    return true;
}

void TextureAlphaChecks(Host& host, const fs::path& output) {
    // One material samples half-transparent black in front and solid blue behind.
    // A white clear makes a missing rear surface show up as grey.
    Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
    Hr(host.device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr),
       "create mixed-alpha diffuse texture");
    D3DLOCKED_RECT lock{};
    Hr(texture->LockRect(0, &lock, nullptr, 0), "lock mixed-alpha diffuse texture");
    for (int y = 0; y < 4; ++y) {
        auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + y * lock.Pitch);
        row[0] = row[1] = 0x80000000u;
        row[2] = row[3] = 0xff0000ffu;
    }
    Hr(texture->UnlockRect(0), "unlock mixed-alpha diffuse texture");
    auto& entry = host.renderer->resourcePool[0];
    auto& background = host.app->state.blackBackgroundEnabled;
    struct Restore {
        ResourcePoolEntry& slot;
        ResourcePoolEntry saved;
        unsigned char& background;
        unsigned char savedBackground;
        ~Restore() { slot = saved; background = savedBackground; }
    } restore{entry, entry, background, background};
    Geometry geometry(host);
    background = 0;
    auto& material = geometry.materials[0];
    wcscpy_s(material.texturePath, L"owned-mixed-alpha");
    entry = {material.texturePath, texture.Get(), 0};
    auto* tag = reinterpret_cast<unsigned char*>(&entry.tag);
    CacheTextureColorAndAlpha(texture.Get(), tag);
    Check(tag[3] == (kTextureAlphaKnown | kTextureUsesAlpha), "detect alpha from the loaded texture");
    for (auto& vertex : geometry.vertices) {
        vertex.uv[0] = vertex.position[2] < .5f ? .25f : .75f;
        vertex.uv[1] = .5f;
    }
    const auto sample = [&](const wchar_t* name, bool two, bool farFirst, DWORD expected) {
        geometry.Set(two, farFirst);
        const auto authored = geometry.indices;
        const DWORD pixel = Capture(host, output / name);
        std::printf("texture alpha %ls RGB=%06x expected=%06x\n", name, unsigned(pixel & 0xffffff), unsigned(expected));
        Check(geometry.indices == authored, "texture alpha preserves the authored index stream");
        for (unsigned shift : {0u, 8u, 16u})
            Check(std::abs(int((pixel >> shift) & 255) - int((expected >> shift) & 255)) <= 2,
                  "texture alpha matches the expected source-over colour with sorting disabled");
    };
    material.diffuse[3] = 1.f;
    sample(L"texture-front.bmp", false, false, 0x7f7f7f);
    sample(L"texture-far-first.bmp", true, true, 0x00007f);
    sample(L"texture-near-first.bmp", true, false, 0x00007f);
    // With both layers translucent, Off must still respect the original face order.
    material.diffuse[3] = .5f;
    sample(L"texture-soft-near-first.bmp", true, false, 0xbfbfbf);
    sample(L"texture-soft-far-first.bmp", true, true, 0x6060bf);

    // The fully translucent front material must wait for a later material's solid texels.
    mdl::ModelMaterialRecord split[]{material, material};
    split[0].faceVertexCount = split[1].faceVertexCount = 3;
    split[1].diffuse[3] = 1.f;
    geometry.record->materials = split;
    geometry.record->materialCount = 2;
    sample(L"texture-split.bmp", true, false, 0x0000bf);

    // Simulate a selector that leaves the front alone and hides the rear via an empty program.
    static unsigned calls[2];
    static bool validInputs;
    validInputs = true;
    calls[0] = calls[1] = 0;
    const auto select = +[](const MmsDx12MaterialDrawV1& draw, bool*, uint32_t mode) noexcept -> ID3D12PipelineState* {
        if (mode != MMS_DX12_GEOMETRY_OBJECT && mode != MMS_DX12_GEOMETRY_OBJECT_SS) return nullptr;
        const auto subset = draw.identity.materialIndex;
        validInputs &= MaterialInputsMatch(draw) && draw.gpu.materialTextures[0].resource &&
            draw.gpu.materialTextures[0].format == DXGI_FORMAT_B8G8R8A8_UNORM &&
            !draw.gpu.materialTextures[1].resource;
        if (subset < 2) ++calls[subset];
        if (subset == 1) draw.program.submit(draw.program.context, nullptr, 0);
        return nullptr;
    };
    Check(MH_Initialize() == MH_OK, "initialize material selector probe");
    struct Unhook { ~Unhook() { MH_Uninitialize(); } } unhook;
    const auto hook = [](auto target, decltype(target) callback) {
        auto* address = reinterpret_cast<void*>(target);
        Check(MH_CreateHook(address, reinterpret_cast<void*>(callback), nullptr) == MH_OK &&
              MH_EnableHook(address) == MH_OK, "install material selector probe");
    };
    hook(&plugins::HasDx12MaterialSelectors, +[](uint32_t) noexcept { return true; });
    hook(&plugins::SelectDx12Material, select);
    sample(L"texture-hidden.bmp", true, false, 0xbfbfbf);
    Check(calls[0] == 1 && calls[1] == 1, "material selector runs once per subset");
    Check(validInputs, "plugin sees the uploaded diffuse format and an empty sphere input");
    geometry.record->materials = geometry.materials.data();
    geometry.record->materialCount = 1;
    std::puts("PASS DX12 mixed texture coverage and authored translucent order with sorting disabled");
}

void BackgroundChecks(Host& host, const fs::path& output) {
    auto& app = *host.app;
    Check(!app.ModelSlot(0), "backgrounds render in an empty scene");
    struct Cleanup {
        MMDApp& app;
        ~Cleanup() {
            ShutdownD3D12Native();
            Release(app.PictureOverlayVertices());
            Release(app.AviOverlayVertices());
            Release(app.PictureBackgroundTexture());
            Release(app.AviBackgroundSurface());
            Release(app.AviBackgroundTexture());
        }
    } cleanup{app};
    for (auto** buffer : {&app.PictureOverlayVertices(), &app.AviOverlayVertices()})
        Hr(host.device->CreateVertexBuffer(6 * 28, D3DUSAGE_WRITEONLY, 0x144, D3DPOOL_MANAGED,
                                          buffer, nullptr), "create background quad");

    // The 4:3 editor maps a 1280-wide placement onto its fitted display area.
    // Sample well inside each band on both the scene and the final HUD capture.
    const RECT scene = app.ViewportRect();
    host.renderer->viewScale = (scene.right - scene.left) * 1.2f / 1280.f;
    struct Sample { double x, y; DWORD rgb; };
    const auto capture = [&](const wchar_t* name, std::initializer_list<Sample> samples) {
        const auto path = output / name;
        Capture(host, path);
        const RECT frame = FramePresentationRect(&app);
        for (const auto& sample : samples) {
            const double x = (scene.left - frame.left + sample.x * (scene.right - scene.left)) / (frame.right - frame.left);
            const double y = (scene.top - frame.top + sample.y * (scene.bottom - scene.top)) / (frame.bottom - frame.top);
            for (DWORD pixel : {ReadPixel(path, sample.x, sample.y), ReadPixel(path.wstring() + L".hud.bmp", x, y)}) {
                if ((pixel & 0xffffff) != sample.rgb)
                    std::printf("background %ls (%.3f, %.3f) RGB=%06lx expected=%06lx\n",
                                name, sample.x, sample.y, pixel & 0xffffff, sample.rgb);
                Check((pixel & 0xffffff) == sample.rgb, "background placement, layer order and colour");
            }
        }
    };
    constexpr DWORD red = 0xff0000, green = 0x00ff00, blue = 0x0000ff, yellow = 0xffff00;
    constexpr UINT width = 16, height = 12;
    const auto fill = [](const D3DLOCKED_RECT& lock, DWORD top, DWORD bottom) {
        for (UINT y = 0; y < height; ++y) {
            auto* row = reinterpret_cast<DWORD*>(static_cast<char*>(lock.pBits) + y * lock.Pitch);
            std::fill_n(row, width, y < height / 2 ? top : bottom);
        }
    };
    const auto picture = [&](DWORD rgb) {
        Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
        Hr(host.device->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                      &texture, nullptr), "create background picture");
        D3DLOCKED_RECT lock{};
        Hr(texture->LockRect(0, &lock, nullptr, 0), "lock background picture");
        fill(lock, rgb | 0xff000000u, rgb | 0xff000000u);
        Hr(texture->UnlockRect(0), "unlock background picture");
        Release(app.PictureBackgroundTexture());
        app.PictureBackgroundTexture() = texture.Detach();
        app.PictureWidth() = width;
        app.PictureHeight() = height;
        app.PictureBackgroundEnabled() = 1;
        PicBgOverlayRefresh(&app);
    };
    auto& aa = app.antialiasing;
    aa.initialized = true;
    aa.enabled = false;
    antialias::PrepareFrame(&app);
    app.PictureScale() = 40;
    app.PictureOffsetX() = 320;
    app.PictureOffsetY() = 240;
    picture(red);
    capture(L"picture.bmp", {{.5, .5, red}, {.125, .5, 0}, {.5, .875, 0}});
    app.PictureScale() = 80;
    app.PictureOffsetX() = app.PictureOffsetY() = 0;
    PicBgOverlayRefresh(&app);
    capture(L"picture-fit.bmp", {{.125, .5, red}, {.5, .875, red}});

    // The AVI decoder writes top-down XRGB. Its unused high byte can be zero.
    Hr(host.device->CreateOffscreenPlainSurface(width, height, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT,
        &app.AviBackgroundSurface(), nullptr), "create decoded AVI surface");
    Hr(host.device->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8,
        D3DPOOL_DEFAULT, &app.AviBackgroundTexture(), nullptr), "create AVI display texture");
    const auto video = [&](DWORD top, DWORD bottom) {
        D3DLOCKED_RECT lock{};
        Hr(app.AviBackgroundSurface()->LockRect(&lock, nullptr, 0), "lock decoded AVI surface");
        fill(lock, top, bottom);
        Hr(app.AviBackgroundSurface()->UnlockRect(), "unlock decoded AVI surface");
    };
    app.AviFrameWidth() = width;
    app.AviFrameHeight() = height;
    app.AviScale() = 40;
    app.AviOffsetX() = 320;
    app.AviOffsetY() = 240;
    app.AviBackgroundEnabled() = 1;
    video(blue, yellow);
    AviBgPlacementRefresh(&app);
    capture(L"layers.bmp", {{.5, .375, blue}, {.5, .625, yellow}, {.125, .5, red}});
    video(yellow, blue);
    capture(L"next-frame.bmp", {{.5, .375, yellow}, {.5, .625, blue}});
    aa.enabled = true;
    aa.algorithm = antialias::Algorithm::Msaa4;
    antialias::PrepareFrame(&app);
    app.viewportRender.automatic = false;
    app.viewportRender.percent = 50;
    capture(L"scaled-msaa.bmp", {{.5, .375, yellow}, {.5, .625, blue}, {.875, .5, red}});
    app.PictureBackgroundEnabled() = 0;
    capture(L"video-only.bmp", {{.5, .375, yellow}, {.125, .5, 0}});
    app.PictureBackgroundEnabled() = 1;
    app.AviBackgroundEnabled() = 0;
    capture(L"video-off.bmp", {{.5, .375, red}, {.5, .625, red}});
    picture(green);
    capture(L"replaced.bmp", {{.5, .5, green}, {.125, .5, green}});
    app.PictureBackgroundEnabled() = 0;
    capture(L"off.bmp", {{.5, .5, 0}, {.875, .5, 0}});
    std::puts("PASS DX12 empty scene picture and AVI composition, placement, refresh, visibility and scaled MSAA");
}

// Leave the native MSAA targets bound. The explicit frame.depth is a different,
// single-sample resource and clearing it would not exercise the depth handoff.
void DrawPreprocessDepth(const MmsDx12ViewportFrameV1& frame, const plugins::Dx12SceneTargetSink* targets) {
    using Microsoft::WRL::ComPtr;
    Check(targets && targets->sceneSamples.Count == 4 && frame.depth->GetDesc().SampleDesc.Count == 1,
          "preprocess sees a single-sample depth alongside the 4x scene");
    constexpr char shader[] = R"(
float4 main(uint i : SV_VertexID) : SV_Position {
    float2 uv = float2((i << 1) & 2, i & 2);
    return float4(2 * uv - 1, .125, 1);
})";
    ComPtr<ID3DBlob> vs, signature;
    Hr(graphics_runtime::Compile(shader, sizeof(shader) - 1, "depth probe", nullptr, nullptr,
                                 "main", "vs_5_1", 0, 0, &vs, nullptr), "compile depth probe");
    D3D12_ROOT_SIGNATURE_DESC empty{};
    Hr(graphics_runtime::SerializeRootSignature(&empty, D3D_ROOT_SIGNATURE_VERSION_1, &signature, nullptr),
       "serialize depth probe root signature");
    ComPtr<ID3D12RootSignature> root;
    Hr(frame.device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                         IID_PPV_ARGS(&root)), "create depth probe root signature");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root.Get();
    desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.SampleMask = UINT_MAX;
    desc.SampleDesc = targets->sceneSamples;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
    auto& blend = desc.BlendState.RenderTarget[0];
    blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = 0;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    auto& depth = desc.DepthStencilState;
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    depth.FrontFace = depth.BackFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                       D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
    ComPtr<ID3D12PipelineState> pipeline;
    Hr(frame.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)), "create depth probe pipeline");
    Check(frame.retain(frame.lifetime, root.Get()) == MMS_OK && frame.retain(frame.lifetime, pipeline.Get()) == MMS_OK,
          "retain depth probe through submission");
    const LONG x = LONG(frame.width / 2), y = LONG(frame.height / 2);
    const D3D12_RECT patch{x - 6, y - 6, x + 6, y + 6};
    frame.commands->RSSetScissorRects(1, &patch);
    frame.commands->SetGraphicsRootSignature(root.Get());
    frame.commands->SetPipelineState(pipeline.Get());
    frame.commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    frame.commands->DrawInstanced(3, 1, 0, 0);
}

bool HardwareChecks(Host& host, const fs::path& output, bool hullOnly, bool layersOnly, bool projectionOnly,
                    bool textureAlphaOnly, bool backgroundOnly) {
    Check(layersOnly || (output.is_absolute() && !fs::exists(output) && fs::is_directory(output.parent_path())),
          "hardware output must be a new absolute directory with an existing parent");
    processor::ResetForTesting();
    host.factory = Direct3DCreate9(D3D_SDK_VERSION);
    if (!host.factory) { std::puts("SKIP hardware: D3D9 runtime unavailable"); return false; }
    std::wstring reason;
    const unsigned ordinal = processor::ResolveRenderer(host.factory, processor::Selection{}, reason);
    const auto& actual = processor::ActualRenderer();
    std::printf("D3D9/D3D12 adapter ordinal=%u id=%llu name=%ls\n", ordinal,
                static_cast<unsigned long long>(actual.adapterId), actual.adapterName.c_str());
    if (!actual.adapterId) { std::puts("SKIP hardware: main D3D9 adapter has no verified LUID"); return false; }
    const auto adapters = gpu::EnumerateAdapters();
    if (std::none_of(adapters.begin(), adapters.end(), [&](const auto& a) { return a.id == actual.adapterId; })) {
        std::puts("SKIP hardware: no matching D3D12 hardware adapter/runtime"); return false;
    }
    ID3D12Debug* debug = nullptr;
    const HRESULT debugResult = graphics_runtime::GetDebugInterface(IID_PPV_ARGS(&debug));
    // Capture validation disables idle accumulation. Enable just the debug layer for the live test.
    if (layersOnly && debug) debug->EnableDebugLayer();
    Release(debug);
    if (!layersOnly && FAILED(debugResult)) { std::puts("SKIP hardware: native capture validation requires the unavailable D3D12 debug component"); return false; }
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = host.window;
    parameters.BackBufferWidth = Host::width;
    parameters.BackBufferHeight = Host::height;
    parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
    Hr(host.factory->CreateDevice(ordinal, D3DDEVTYPE_HAL, host.window,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &parameters, &host.device),
        "create actual matched D3D9 HAL device");
    processor::RecordDeviceResult(true, false, L"");
    host.renderer->device = host.device; host.renderer->d3d9 = host.factory;
    host.renderer->hwnd = host.window; host.renderer->aspectRatio = 1;
    host.app->Renderer() = host.renderer.get();
    RECT client{};
    Check(GetClientRect(host.window, &client) != FALSE, "read owned viewport client");
    const auto panels = MainPanelLayout(host.app.get(), client.bottom);
    const auto rows = FitViewportToolbarRows(panels.bottomTop, ui_scale::Percent());
    FrameViewportGeometry geometryBounds;
    Check(CalculateFrameViewport(client, host.app->SidebarWidth(), 0, FrameViewportMode::Docked,
        host.app->RenderWidth(), host.app->RenderHeight(), geometryBounds,
        0, 0, 0, panels.bottomExtra, rows), "calculate an admissible editor viewport");
    host.app->ViewportRect() = geometryBounds.scene;
    Check(FrameViewportRenderable(host.app.get()), "main viewport size is admitted by the actual route");
    Hr(host.device->SetTransform(D3DTS_WORLD, &host.identity), "set owned world transform");
    Hr(host.device->SetTransform(D3DTS_VIEW, &host.identity), "set owned view transform");
    Hr(host.device->SetTransform(D3DTS_PROJECTION, &host.identity), "set owned projection transform");
    Check(d3dx::Get().Load(), "load real D3DX math for model packing");
    if (!layersOnly) Check(fs::create_directory(output), "create only the fresh hardware output directory");
    host.app->TransparentMaterialSortPrecision() = TransparentSortPrecision::Off;
    host.app->TransparentSortCrossObjects() = false;
    EnableD3D12Native(true, !layersOnly);
    if (backgroundOnly) {
        BackgroundChecks(host, output);
        return true;
    }
    if (!hullOnly && !layersOnly && !projectionOnly) {
        SphereUvChecks(host, output);
        TextureAlphaChecks(host, output);
    }
#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
    if (layersOnly) CheckViewAlpha(host);
    if (layersOnly) CheckCameraShadows(host);
#endif
    Geometry geometry(host);
    if (textureAlphaOnly) {
        geometry.materials[0].diffuse[3] = 1.f;
        MipChecks(host, geometry, output);
        return true;
    }
    if (layersOnly) {
        LayerChecks(host, geometry, SUCCEEDED(debugResult));
        return true;
    }
    const auto pixels=[&](const fs::path& file){
        std::ifstream stream(file,std::ios::binary);BITMAPFILEHEADER header{};BITMAPINFOHEADER info{};
        stream.read(reinterpret_cast<char*>(&header),sizeof header);stream.read(reinterpret_cast<char*>(&info),sizeof info);
        std::vector<DWORD> data(size_t(info.biWidth)*unsigned(-info.biHeight));stream.seekg(header.bfOffBits);
        stream.read(reinterpret_cast<char*>(data.data()),data.size()*4);Check(bool(stream),"read AA capture pixels");return data;
    };
    if (projectionOnly) {
        // Tilt the projected plane into view. The body still covers the
        // center at z=.2, while the ground shadow extends past its edge.
        auto projection = host.identity;
        projection._32 = .8f;
        Hr(host.device->SetTransform(D3DTS_PROJECTION, &projection), "tilt ground shadow into view");
        host.app->LightDirection()[1] = -1.f;
        host.app->ProjectedShadowDiffuseAlpha() = 1.f;
        host.app->SetProjectedShadowAmbient(0.f);
        host.app->state.blackBackgroundEnabled = 0;
        geometry.materials[0].diffuse[3] = 1.f;
        auto& aa = host.app->antialiasing;
        aa.initialized = aa.enabled = true;
        aa.algorithm = antialias::Algorithm::Msaa4;
        antialias::PrepareFrame(host.app.get());
        host.app->GroundShadowEnabled() = true;
        Capture(host, output / L"projection-stock.bmp");
        const auto stock = pixels(output / L"projection-stock.bmp");
        DepthProbe depth;
        const auto capture = [&](const wchar_t* name, bool shadow, float expectedCenter = .2f) {
            host.app->GroundShadowEnabled() = shadow;
            const auto calls = depth.calls;
            Capture(host, output / name);
            Check(depth.calls > calls, "projection publishes a fresh viewport depth");
            depth.Verify(expectedCenter);
            depth.WriteDepth(output / (std::wstring(name) + L".r32"), expectedCenter);
            return pixels(output / name);
        };
        const auto off = capture(L"projection-off.bmp", false);
        const auto on = capture(L"projection-on.bmp", true);
        Check(on != off, "MSAA projected geometry changes the scene");
        Check(on == stock, "MSAA projection matches with and without a viewport depth consumer");
        Check(capture(L"projection-restored.bmp", false) == off, "projection leaves no depth or stencil history");
        Check(capture(L"projection-reused.bmp", true) == on, "reused MSAA depth produces identical output");

        // Contrast the white body against black to make occlusion observable
        // in the color output as well as the viewport depth readback.
        host.app->state.blackBackgroundEnabled = 1;
        const auto body = capture(L"prepass-control.bmp", true);
        static MmsResult prepassResult;
        const auto preprocess = +[](const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1&,
                                    const plugins::Dx12SceneTargetSink* targets,
                                    const MmsDx12VideoSampleInfoV1*) noexcept -> std::int32_t {
            try {
                DrawPreprocessDepth(frame, targets);
                return prepassResult;
            } catch (const std::exception& e) {
                DepthProbe::active->error = e.what();
                return MMS_E_FAILED;
            }
        };
        auto* prepassHook = reinterpret_cast<void*>(&plugins::RecordDx12ViewportPreprocess);
        Check(MH_CreateHook(prepassHook, reinterpret_cast<void*>(preprocess), nullptr) == MH_OK &&
              MH_EnableHook(prepassHook) == MH_OK, "install depth-writing preprocessor");
        prepassResult = MMS_OK;
        const auto occluded = capture(L"prepass-ok.bmp", true, .125f);
        Check(occluded != body, "preprocess depth occludes the near body without color writes");
        prepassResult = MMS_E_NOT_FOUND;
        Check(capture(L"prepass-declined.bmp", true, .125f) == occluded,
              "declining the pass cannot undo previously recorded depth writes");
        Check(MH_DisableHook(prepassHook) == MH_OK && MH_RemoveHook(prepassHook) == MH_OK,
              "remove depth-writing preprocessor");
        Check(capture(L"prepass-reset.bmp", true) == body, "native depth resets after preprocess removal");
        host.app->state.blackBackgroundEnabled = 0;
        for (const auto algorithm : {antialias::Algorithm::Msaa2, antialias::Algorithm::Msaa8}) {
            aa.algorithm = algorithm;
            antialias::PrepareFrame(host.app.get());
            const std::wstring prefix = algorithm == antialias::Algorithm::Msaa2 ? L"depth2-" : L"depth8-";
            const auto clear = capture((prefix + L"off.bmp").c_str(), false);
            const auto projected = capture((prefix + L"on.bmp").c_str(), true);
            Check(projected != clear, "MSAA sample change preserves visible ground projection");
            Check(capture((prefix + L"reuse.bmp").c_str(), true) == projected,
                  "MSAA sample change preserves viewport output on reuse");
        }
        // The same native single-target shaders also run with AA disabled.
        aa.enabled = false;
        antialias::PrepareFrame(host.app.get());
        const auto singleClear = capture(L"depth1-off.bmp", false);
        const auto singleProjected = capture(L"depth1-on.bmp", true);
        Check(singleProjected != singleClear, "single-sample ground projection is visible");
        Check(capture(L"depth1-reuse.bmp", true) == singleProjected,
              "single-sample projection preserves viewport output on reuse");

        // Suppressing the last shell forces a late D32S8 -> D32 handoff.
        // The first shell must remain visible across the switch.
        ShutdownD3D12Native();
        model_vertex_cache::Forget(reinterpret_cast<unsigned char*>(geometry.record.get()));
        geometry.Set(true, true);
        std::swap(geometry.indices[2], geometry.indices[4]); // back-facing shell before the near body
        for (unsigned i : {10u, 3u, 8u}) {
            auto& vertex = geometry.vertices[i];
            vertex.position[2] = .3f;
            vertex.normal[0] = .8f;
            vertex.normal[2] = .6f;
            vertex.edgeDisabled = 0;
        }
        mdl::ModelMaterialRecord split[]{geometry.materials[0], geometry.materials[0]};
        for (auto& material : split) {
            material.faceVertexCount = 3;
            material.doubleSided = 1;
        }
        geometry.record->edgeScale = 40.f;
        geometry.record->materials = split;
        geometry.record->materialCount = 2;
        text_encoding::SetMaterialNames(*geometry.record, {{L"衣装", L"Costume"}, {L"", L"English fallback"}});
        struct ClearNames {
            mdl::ModelRecord& model;
            ~ClearNames() { text_encoding::ForgetMaterialNames(model); }
        } clearNames{*geometry.record};
        host.app->CameraPerspective() = 1;
        aa.enabled = true;
        aa.algorithm = antialias::Algorithm::Msaa4;
        aa.silhouetteHullEnabled = false;
        antialias::PrepareFrame(host.app.get());

        Microsoft::WRL::ComPtr<IUnknown> owner;
        D3DMATERIAL9 material{};
        mdl::AccessoryRecord accessory{};
        // Only the first material has an extruded rim. Alternate its alpha
        // without touching indices, then change only the accessory suffix.
        {
            static constexpr char triangle[] = "xof 0303txt 0032\nMesh tri {3;-1;0;0;,0;1;0;,1;0;0;;1;3;0,1,2;;"
                "MeshMaterialList {1;1;0;;Material {1;1;1;1;;1;0;0;0;;0;0;0;;}}}";
            DWORD count = 0;
            void* mesh = nullptr;
            Hr(d3dx::Get().loadMeshFromXInMemory(triangle, sizeof(triangle) - 1, 0x220, host.device,
                nullptr, nullptr, nullptr, &count, &mesh), "load offscreen accessory for outline history");
            owner.Attach(static_cast<IUnknown*>(mesh));
            material.Diffuse = {1, 1, 1, 1};
            accessory.mesh = mesh;
            accessory.materials = &material;
            accessory.materialCount = 1;
            accessory.scale = accessory.opacity = 1;
            accessory.position[0] = 10;
            accessory.parentModel = accessory.parentBone = -1;
            host.app->AccessorySlot(0) = &accessory;
            struct Detach { Host& host; ~Detach() { host.app->AccessorySlot(0) = nullptr; } } detach{host};

            static unsigned slot, vertices, indices, modelInputs, accessoryInputs;
            static unsigned replayEdgeCount, replayEdgeMask;
            static bool inputsValid, expectScreen, replayEdges;
            inputsValid = true;
            expectScreen = replayEdges = false;
            modelInputs = accessoryInputs = 0;
            const auto observe = +[](const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1&,
                                     const plugins::Dx12SceneTargetSink* sink, const MmsDx12VideoSampleInfoV1*) noexcept -> std::int32_t {
                slot = frame.slot;
                vertices = frame.vertexCount;
                indices = frame.indexCount;
                if (!sink || !frame.recordOffscreen) {
                    inputsValid = false;
                    return MMS_E_NOT_FOUND;
                }
                const auto& targets = sink->initial;
                MmsDx12OffscreenPassV1 pass{};
                pass.h = {sizeof(pass), 1, 0};
                pass.width = frame.width;
                pass.height = frame.height;
                pass.color = targets.color.view;
                pass.depth = targets.depth.view;
                pass.colorFormat = targets.color.format;
                pass.depthFormat = targets.depth.format;
                if (replayEdges) pass.flags = MMS_DX12_OFFSCREEN_PASS_EDGE;
                pass.select = [](void*, const MmsDx12OffscreenDrawV1* draw, ID3D12PipelineState**) -> MmsResult {
                    inputsValid &= MaterialInputsMatch(*draw);
                    if (draw->material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) {
                        ++accessoryInputs;
                        const auto* maps = draw->gpu.materialTextures;
                        inputsValid &= (maps[0].resource != nullptr) == expectScreen &&
                            (!expectScreen || maps[0].format == DXGI_FORMAT_B8G8R8A8_UNORM) &&
                            !maps[1].resource && !maps[2].resource;
                    } else {
                        inputsValid &= ZPlotProbe::HasModelName(draw->identity);
                        if (draw->program.mode == MMS_DX12_GEOMETRY_EDGE) {
                            inputsValid &= replayEdges;
                            ++replayEdgeCount;
                            if (draw->identity.materialIndex < 2) replayEdgeMask |= 1u << draw->identity.materialIndex;
                        } else ++modelInputs;
                    }
                    return MMS_E_NOT_FOUND;
                };
                inputsValid &= frame.recordOffscreen(frame.offscreen, &pass) == MMS_OK;
                return MMS_E_NOT_FOUND;
            };
            Check(MH_CreateHook(prepassHook, reinterpret_cast<void*>(observe), nullptr) == MH_OK &&
                  MH_EnableHook(prepassHook) == MH_OK, "observe outline slot and packed geometry");
            const auto authored = geometry.indices;
            const auto snapshot = [&](const std::wstring& name) {
                slot = UINT_MAX;
                const auto file = L"outline-" + name + L".bmp";
                const bool visible = geometry.record->loadComplete != 0;
                auto color = capture(file.c_str(), false, visible ? .2f : 1.f);
                const unsigned tail = accessory.visible ? 3u : 0u;
                Check(slot < 3 && geometry.indices == authored &&
                      vertices == (visible ? geometry.record->vertexCount : 0u) + tail &&
                      indices == (visible ? geometry.record->indexCount : 0u) + tail,
                      "viewport uses the current model and accessory streams without editing model indices");
                std::vector<DWORD> z(color.size());
                std::ifstream stream(output / (file + L".r32"), std::ios::binary);
                stream.read(reinterpret_cast<char*>(z.data()), z.size() * sizeof(DWORD));
                Check(bool(stream), "read complete outline depth capture");
                return std::make_pair(std::move(color), std::move(z));
            };
            split[0].diffuse[3] = 0;
            const auto absent = snapshot(L"alpha-off");
            split[0].diffuse[3] = 1;
            const auto visible = snapshot(L"alpha-on");
            Check(visible.first != absent.first, "material alpha changes the visible outline");
            unsigned slots[2]{};
            for (unsigned i = 0; i < 6; ++i) {
                split[0].diffuse[3] = float(i & 1);
                Check(snapshot(L"alpha-" + std::to_wstring(i)) == ((i & 1) ? visible : absent),
                      "restoring material alpha restores outline pixels and depth");
                slots[i & 1] |= 1u << slot;
            }
            Check(slots[0] == 7 && slots[1] == 7, "both material states reach all three frame slots");
            // Offscreen selection can request the edge of an alpha-zero body.
            // Only its edge flag changes while the main image stays unchanged.
            replayEdges = true;
            split[0].diffuse[3] = 0;
            const auto checkReplay = [&](const wchar_t* name, bool firstEdge) {
                split[0].doubleSided = firstEdge;
                replayEdgeCount = replayEdgeMask = 0;
                Check(snapshot(name) == absent, "offscreen edge selection preserves main color and depth");
                Check(inputsValid && replayEdgeCount == (firstEdge ? 2u : 1u) && replayEdgeMask == (firstEdge ? 3u : 2u),
                      "offscreen edges follow the enabled material indices even with zero body alpha");
            };
            checkReplay(L"replay-both", true);
            checkReplay(L"replay-last", false);
            checkReplay(L"replay-restored", true);
            split[0].diffuse[3] = 1;
            replayEdges = false;
            // Screen input starts empty, uses the previous scene on the next
            // visible frame, then returns to an ordinary untextured material.
            std::uint8_t textureType = 3;
            accessory.textureTypes = &textureType;
            for (unsigned i = 0; i < 6; ++i) {
                accessory.visible = !(i & 1);
                if (i == 4) textureType = 0;
                expectScreen = i == 2;
                Check(snapshot(L"accessory-" + std::to_wstring(i)) == visible,
                      "appending or removing accessory geometry preserves the model outline and depth");
            }
            accessory.textureTypes = nullptr;
            Check(inputsValid && modelInputs && accessoryInputs == 3, "offscreen texture inputs follow screen replacement and removal");
            geometry.record->loadComplete = 0;
            Check(snapshot(L"hidden").second != visible.second, "a hidden model leaves no stale depth");
            geometry.record->loadComplete = 1;
            Check(snapshot(L"restored") == visible, "restoring the model restores outline pixels and depth");

            // Hidden models do not remove their textures from the scene pool.
            // Use the same first three heap entries for a visible white model,
            // a screen accessory capturing black, then the same white model.
            host.app->state.blackBackgroundEnabled = 1;
            split[0].faceVertexCount = 6;
            geometry.record->materialCount = 1;
            textureType = 3;
            accessory.textureTypes = &textureType;
            decltype(visible.first) white;
            for (unsigned phase = 0; phase < 3; ++phase) {
                unsigned mask = 0;
                expectScreen = phase == 1;
                accessory.visible = expectScreen;
                geometry.record->loadComplete = !expectScreen;
                for (unsigned i = 0; i < 3; ++i) {
                    const auto calls = accessoryInputs;
                    auto image = snapshot(L"screen-" + std::to_wstring(phase * 3 + i));
                    mask |= 1u << slot;
                    Check(accessoryInputs == calls + unsigned(expectScreen), "offscreen selection tracks the visible object");
                    if (!phase && !i) white = image.first;
                    Check(expectScreen ? image.first != white : image.first == white,
                          "model pixels recover after screen overrides its descriptor");
                }
                Check(mask == 7 && inputsValid, "all frame slots bind the current screen input");
            }
            accessory.textureTypes = nullptr;
            split[0].faceVertexCount = 3;
            geometry.record->materialCount = 2;
            host.app->state.blackBackgroundEnabled = 0;
            Check(MH_DisableHook(prepassHook) == MH_OK && MH_RemoveHook(prepassHook) == MH_OK,
                  "remove outline stream observer");
        }

        struct EdgeProbe {
            ZPlotProbe zplot;
            unsigned projected = 0, edges = 0, suppressed = 0;
            unsigned hideShadow = 0, skipped = 0;
            bool rejectSecond = false, revoked = false;
            bool hideFirst = false, valid = true;
            bool rejectFirstShadow = false, shadowRevoked = false;
            int expectedVertices = 12;
            uint64_t frameSerial = 0;
            unsigned accessoryShadows = 0;
            float shadowColor[2][4]{{0, 0, 0, .65f}, {0, 0, 0, .65f}};
        };
        static EdgeProbe probe;
        const auto select = +[](const MmsDx12MaterialDrawV1& draw, bool* ready, uint32_t mode) noexcept -> ID3D12PipelineState* {
            if (!(draw.material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) &&
                !ZPlotProbe::HasModelName(draw.identity, probe.zplot.replaced)) {
                probe.valid = probe.zplot.valid = false;
                return nullptr;
            }
            if (probe.zplot.mode != ZPlotProbe::Mode::Disabled) {
                if (probe.zplot.mode == ZPlotProbe::Mode::Fixed || probe.zplot.mode == ZPlotProbe::Mode::Shader) {
                    probe.zplot.CheckAddress(draw, mode);
                } else if (mode == MMS_DX12_GEOMETRY_ZPLOT) {
                    DepthProbe::active->zplot = draw.script.colors[0].resource;
                    probe.zplot.Select(draw, ready);
                }
                return nullptr;
            }
            if (!draw.pipeline || !draw.program.context || !draw.program.submit || !draw.script.submit) {
                probe.valid = false;
                return nullptr;
            }
            if (!probe.frameSerial) probe.frameSerial = draw.gpu.frameSerial;
            probe.valid &= draw.reserved == 0 && draw.material.reserved == 0 && draw.program.mode == mode &&
                draw.gpu.frameSerial && draw.gpu.frameSerial == probe.frameSerial;
            if (mode != MMS_DX12_GEOMETRY_SHADOW) {
                probe.valid &= draw.state.stencilRef == 0 && draw.state.worldSuffix[5] == 1.f &&
                    std::all_of(draw.groundShadowColor, draw.groundShadowColor + 4, [](float c) { return c == 0.f; });
            }
            if (mode == MMS_DX12_GEOMETRY_SHADOW) {
                const bool accessory = (draw.material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) != 0;
                const auto subset = draw.identity.materialIndex;
                const auto& fixed = draw.mmeColors;
                constexpr float specular[4]{0, 0, 0, .1f}, diffuse[4]{0, 0, 0, 1.f};
                const auto& script = draw.script;
                const auto* world = draw.state.worldSuffix;
                probe.valid &= script.scene && script.scene->readObject && script.scene->offscreen &&
                    script.colors[0].resource && script.depth.resource && script.depth.view.ptr &&
                    script.depth.format == draw.pipeline->DSVFormat &&
                    script.depth.samples.Count == draw.pipeline->SampleDesc.Count &&
                    draw.state.stencilRef == 2 && world[0] == 1.f && world[5] == 0.f &&
                    world[10] == 1.f && world[15] == 1.f && std::abs(world[13]) == .1f;
                probe.valid &= MaterialInputsMatch(draw, true) && ready && !*ready &&
                    draw.pipeline->DSVFormat == DXGI_FORMAT_D32_FLOAT_S8X24_UINT &&
                    std::equal(fixed.egColor, fixed.egColor + 3, probe.shadowColor[0]) &&
                    fixed.egColor[3] == (accessory ? .7f : 1.f) &&
                    std::equal(fixed.spcColor, fixed.spcColor + 4, specular) &&
                    std::equal(fixed.difColor, fixed.difColor + 4, diffuse);
                if (accessory) {
                    probe.valid &= std::equal(draw.groundShadowColor, draw.groundShadowColor + 3, probe.shadowColor[0]) &&
                        draw.groundShadowColor[3] == .7f;
                    ++probe.accessoryShadows;
                    return nullptr;
                }
                probe.valid &= draw.counts.vertexCount == probe.expectedVertices && draw.counts.subsetCount == 2 &&
                    draw.material.firstIndex == subset * 3 && draw.material.indexCount == 3 &&
                    !(draw.material.flags & MMS_DX12_VIEWPORT_MATERIAL_ALPHA);
                probe.valid &= subset == probe.projected && subset < 2 &&
                    std::equal(draw.groundShadowColor, draw.groundShadowColor + 4, probe.shadowColor[subset]);
                ++probe.projected;
                if (probe.rejectFirstShadow && subset == 0 && ready && !*ready &&
                    script.submit(draw.program.context, nullptr, 0) == MMS_OK && *ready) {
                    *ready = false;
                    probe.shadowRevoked = true;
                }
                if (subset < 2 && (probe.hideShadow & (1u << subset)) &&
                    draw.program.submit(draw.program.context, nullptr, 0) == MMS_OK && ready && *ready)
                    ++probe.skipped;
            }
            if (probe.rejectSecond && draw.identity.materialIndex == 1 &&
                (mode == MMS_DX12_GEOMETRY_OBJECT || mode == MMS_DX12_GEOMETRY_OBJECT_SS)) {
                // A selector can submit a script and then decline the material. The manager
                // revokes readiness, leaving the native draw responsible for its bindings.
                if (ready && !*ready && draw.script.submit &&
                    draw.script.submit(draw.program.context, nullptr, 0) == MMS_OK && *ready) {
                    *ready = false;
                    probe.revoked = true;
                }
            }
            if (mode != MMS_DX12_GEOMETRY_EDGE) return nullptr;
            const auto subset = draw.identity.materialIndex;
            probe.valid &= subset == probe.edges && draw.pipeline->SampleDesc.Count == 4 &&
                draw.pipeline->DSVFormat == DXGI_FORMAT_D32_FLOAT && ready && !*ready;
            ++probe.edges;
            if (probe.hideFirst || subset == 1) {
                if (draw.program.submit(draw.program.context, nullptr, 0) == MMS_OK && ready && *ready)
                    ++probe.suppressed;
            }
            return nullptr;
        };
        // DepthProbe owns MinHook until the projection suite exits.
        const auto hook = [](auto target, decltype(target) callback) {
            auto* address = reinterpret_cast<void*>(target);
            Check(MH_CreateHook(address, reinterpret_cast<void*>(callback), nullptr) == MH_OK &&
                  MH_EnableHook(address) == MH_OK, "install late edge selector");
        };
        hook(&plugins::HasDx12MaterialSelectors, +[](uint32_t) noexcept { return true; });
        hook(&plugins::SelectDx12Material, select);
        uint64_t lastProjectionFrame = 0;
        const auto checkFrameSerial = [&] {
            Check(probe.frameSerial > lastProjectionFrame, "material callbacks use the new frame serial");
            lastProjectionFrame = probe.frameSerial;
        };
        const auto edgeFrame = [&](const wchar_t* name, bool hideFirst, unsigned hideShadow = 0) {
            probe = {};
            probe.hideFirst = hideFirst;
            probe.hideShadow = hideShadow;
            auto color = capture(name, true);
            checkFrameSerial();
            Check(probe.valid && probe.projected == 2 && probe.skipped == ((hideShadow & 1u) + (hideShadow >> 1)) &&
                  probe.edges == 2 &&
                  probe.suppressed == (hideFirst ? 2u : 1u), "selector sees both projections and overrides the final edge");
            return color;
        };
        const auto hidden = edgeFrame(L"projection-edges-hidden.bmp", true);
        const auto mixed = edgeFrame(L"projection-edge-last.bmp", false);
        Check(mixed != hidden, "stock visible outline survives the last material's depth handoff");

        // Both triangles use the same projection constants. A selector can still hide either one.
        const auto none = edgeFrame(L"projection-no-shadows.bmp", true, 3);
        const auto first = edgeFrame(L"projection-first-shadow.bmp", true, 2);
        const auto last = edgeFrame(L"projection-last-shadow.bmp", true, 1);
        Check(first != none && last != none && first != last,
              "stock projections survive a material override on either side");
        Check(edgeFrame(L"projection-both-restored.bmp", true) == hidden,
              "uninterrupted stock projections return after per-material suppression");
        std::fill_n(split[0].diffuse, 3, 0.f);
        std::fill_n(split[0].ambient, 3, 0.f);
        const auto bodyStock = edgeFrame(L"projection-body-stock.bmp", true);
        probe = {};
        probe.hideFirst = probe.rejectSecond = true;
        probe.rejectFirstShadow = true;
        const auto declined = capture(L"projection-body-declined.bmp", true);
        checkFrameSerial();
        Check(probe.shadowRevoked && probe.projected == 2,
              "declining the first shadow script leaves both projection callbacks active");
        Check(probe.valid && probe.revoked && declined == bodyStock,
              "a declined script restores native material constants for the second subset");

        // Exercise real self-shadow selectors separately from ground projection.
        const auto oldMode = host.app->SelfShadowMode();
        const auto oldEnabled = host.app->state.selfShadowEnabled;
        const auto oldToon = geometry.record->toonFlag;
        const auto oldDistance = host.app->ShadowDistance();
        const auto oldLimit = host.app->ShadowResolutionLimit();
        // Resolve the 0.1-unit separation between the two overlapping faces.
        host.app->ShadowDistance() = .05f;
        host.app->ShadowResolutionLimit() = 1024;
        host.app->state.selfShadowEnabled = 1;
        host.app->SelfShadowMode() = 1;
        geometry.record->toonFlag = 1;
        const auto selfShadow = [&](const wchar_t* name, ZPlotProbe::Mode mode) {
            probe = {};
            probe.zplot.mode = mode;
            split[0].doubleSided = mode == ZPlotProbe::Mode::Sampler ? 0 : 1;
            depth.zplot.Reset();
            const auto calls = depth.calls;
            host.app->GroundShadowEnabled() = false;
            Capture(host, output / name);
            Check(probe.zplot.valid && probe.zplot.subsets == 2, "ZPlot preserves subset order and culling");
            Check(depth.calls > calls && depth.zplot, "read the current frame's selected shadow map");
            auto pixels = depth.ReadPixels();
            depth.zplot.Reset();
            return pixels;
        };
        selfShadow(L"self-shadow-sampler.bmp", ZPlotProbe::Mode::Sampler);
        Check(probe.zplot.pointMip == probe.zplot.accepted, "ZPlot exposes the device anisotropic point mip capability");
        const auto both = selfShadow(L"self-shadow-stock.bmp", ZPlotProbe::Mode::Stock);
        const auto onlyFirst = selfShadow(L"self-shadow-hidden-last.bmp", ZPlotProbe::Mode::HideLast);
        const auto onlyLast = selfShadow(L"self-shadow-hidden-first.bmp", ZPlotProbe::Mode::HideFirst);
        Check(both.size() == onlyFirst.size() && both.size() == onlyLast.size() &&
              both != onlyFirst && both != onlyLast, "each ZPlot subset contributes distinct shadow texels");
        bool nearest = true;
        for (size_t i = 0; i < both.size(); ++i)
            nearest &= both[i] == (std::min)(onlyFirst[i], onlyLast[i]);
        Check(nearest, "merged ZPlot depth equals the two individual shadows");
        Check(selfShadow(L"self-shadow-declined.bmp", ZPlotProbe::Mode::DeclineLast) == both,
              "declining an empty ZPlot script restores both stock subsets");
        const auto previousAmbient = split[1].ambient[0];
        split[1].ambient[0] = .375f;
        Check(selfShadow(L"self-shadow-material-last.bmp", ZPlotProbe::Mode::MaterialLast) == both,
              "a plugin after a stock ZPlot run receives its own material constants");
        split[1].ambient[0] = previousAmbient;
        const auto firstAmbient = split[0].ambient[0];
        split[0].ambient[0] = .375f;
        Check(selfShadow(L"self-shadow-material-first.bmp", ZPlotProbe::Mode::MaterialFirst) == both,
              "a stock ZPlot run after a plugin preserves both subsets' depth");
        split[0].ambient[0] = firstAmbient;

        // Keep self-shadow and both subsets active. Only the model switches
        // between the fixed toon path and shader materials across gathers.
        Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRROR), "set inherited sampler U");
        Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_MIRROR), "set inherited sampler V");
        Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSW, D3DTADDRESS_WRAP), "set inherited sampler W");
        const auto checkToonAddress = [&](const wchar_t* file, bool shader) {
            geometry.record->toonFlag = shader;
            probe = {};
            probe.zplot.mode = shader ? ZPlotProbe::Mode::Shader : ZPlotProbe::Mode::Fixed;
            probe.zplot.expectedW = D3DTADDRESS_WRAP;
            Capture(host, output / file);
            Check(probe.zplot.valid && probe.zplot.addressMask == 0x3c,
                  "both model bodies and edges clamp only while fixed toon draws are present");
        };
        checkToonAddress(L"toon-edge-fixed.bmp", false);
        checkToonAddress(L"toon-edge-shader.bmp", true);
        checkToonAddress(L"toon-edge-restored.bmp", false);
        geometry.record->toonFlag = 1;

        // The two accessory slots exchange render order across frames. Only the
        // post-model accessory receives WRAP, even though ZPlot follows slot order.
        {
            const auto oldSplit = host.app->AccessoryRenderSplitOrder();
            accessory.visible = accessory.shadowEnabled = 1;
            auto other = accessory;
            host.app->AccessoryRenderSplitOrder() = 1;
            host.app->AccessorySlot(0) = &accessory;
            host.app->AccessorySlot(1) = &other;
            const auto checkSamplers = [&](const wchar_t* file, unsigned tailSlot, DWORD w) {
                accessory.order = tailSlot == 0;
                other.order = tailSlot == 1;
                Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP), "set sampler U");
                Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP), "set sampler V");
                Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSW, w), "set sampler W");
                probe = {};
                probe.zplot.mode = ZPlotProbe::Mode::Snapshot;
                probe.zplot.tailSlot = tailSlot;
                probe.zplot.expectedW = w;
                Capture(host, output / file);
                depth.zplot.Reset();
                Check(probe.zplot.valid && probe.zplot.subsets == 4, "ZPlot sampler states follow frame and split");
            };
            checkSamplers(L"self-shadow-split-first.bmp", 1, D3DTADDRESS_CLAMP);
            checkSamplers(L"self-shadow-split-second.bmp", 0, D3DTADDRESS_WRAP);

            // Without self-shadow all three address variants share one technique.
            host.app->state.selfShadowEnabled = 0;
            Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRROR), "mirror sampler U");
            Hr(host.device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_MIRROR), "mirror sampler V");
            probe = {};
            probe.zplot.mode = ZPlotProbe::Mode::Fixed;
            probe.zplot.expectedW = D3DTADDRESS_WRAP;
            Capture(host, output / L"fixed-sampler-split.bmp");
            Check(probe.zplot.valid && probe.zplot.addressMask == 0x3f,
                  "both accessories, model bodies and edges expose their own sampler state");

            // Replace the material table in the same slot without changing either subset index.
            mdl::ModelMaterialRecord replacement[]{split[0], split[1]};
            geometry.record->materials = replacement;
            text_encoding::SetMaterialNames(*geometry.record, {{L"New material", L""}, {L"", L""}});
            probe.zplot.replaced = true;
            probe.zplot.addressMask = 0;
            Capture(host, output / L"fixed-material-replaced.bmp");
            Check(probe.zplot.valid && probe.zplot.addressMask == 0x3f,
                  "model bodies and edges receive the replacement name and the empty name");
            geometry.record->materials = split;
            host.app->AccessorySlot(0) = host.app->AccessorySlot(1) = nullptr;
            host.app->AccessoryRenderSplitOrder() = oldSplit;
        }
        host.app->ShadowDistance() = oldDistance;
        host.app->ShadowResolutionLimit() = oldLimit;
        host.app->state.selfShadowEnabled = oldEnabled;
        host.app->SelfShadowMode() = oldMode;
        geometry.record->toonFlag = oldToon;

        // Each PMX triangle starts with a vertex assigned to the other material.
        // The selector sees lit shadow RGB and the first vertex's quantized alpha.
        mdl::PmxVertex pmx[6]{};
        std::uint32_t pmxIndices[]{3, 1, 2, 0, 4, 5};
        for (unsigned i = 0; i < 6; ++i) {
            const auto& source = geometry.vertices[geometry.indices[2 * i]];
            std::copy_n(source.position, 3, pmx[i].position);
            std::copy_n(source.normal, 3, pmx[i].normal);
            pmx[i].weightType = mdl::PmxWeightType::bdef1;
            pmx[i].materialIndex = i / 3;
        }
        auto& model = *geometry.record;
        model.physicsMode = 2;
        model.rawVertices = nullptr;
        model.pmxVertices = pmx;
        mdl::MaterialMorphPool base[2]{}, add[2]{}, mul[2]{};
        for (auto& layer : mul) {
            std::fill_n(layer.channels.textureTint, 4, 1.f);
            std::fill_n(layer.channels.sphereTint, 4, 1.f);
            std::fill_n(layer.channels.toonTint, 4, 1.f);
        }
        model.materialMorphPools = {base, add, mul};
        model.vertexCount = 6;
        model.pmxVertexIndexSize = 4;
        model.indices = pmxIndices;
        for (auto& part : split) {
            part.flags = 3;
            part.edgeSize = 1.f;
        }
        split[0].edgeColor[3] = .25f;
        split[1].edgeColor[3] = .75f;
        host.app->SetProjectedShadowAmbient(.5f);
        host.app->SceneLight().Ambient = {.25f, .5f, .75f, 1.f};
        host.app->GroundShadowEnabled() = true;
        host.app->AccessorySlot(0) = &accessory;
        const auto checkShadowColor = [&](const wchar_t* name, bool opaque) {
            host.app->state.selfShadowEnabled = opaque;
            probe = {};
            probe.expectedVertices = 6;
            probe.zplot.replaced = true;
            for (unsigned i = 0; i < 2; ++i) {
                auto& rgba = probe.shadowColor[i];
                rgba[0] = .125f; rgba[1] = .25f; rgba[2] = .375f;
                if (!opaque) rgba[3] = (i ? 63.f : 191.f) * (1.f / 255.f) * .65f;
            }
            Capture(host, output / name);
            checkFrameSerial();
            Check(probe.valid && probe.projected == 2 && probe.accessoryShadows == 1,
                  "projection uses current packed alpha and distinct fixed colors for models and accessories");
        };
        checkShadowColor(L"projection-pmx-alpha.bmp", false);
        checkShadowColor(L"projection-pmx-opaque.bmp", true);
        host.app->AccessorySlot(0) = nullptr;
        host.app->state.selfShadowEnabled = oldEnabled;
        geometry.record->materials = geometry.materials.data();
        geometry.record->materialCount = 1;
        std::puts("PASS single-sample and MSAA ground projection, viewport depth and frame reuse");
        return true;
    }
    if(hullOnly) {
        host.app->antialiasing.initialized=true;
        SilhouetteChecks(host,geometry,output,pixels);
        return true;
    }
    const DWORD one = Capture(host, output / L"one-face.bmp");
    geometry.Set(true, false);
    const auto sourceIndices = geometry.indices;
    const DWORD nearFirst = Capture(host, output / L"near-first.bmp");
    Check(geometry.indices == sourceIndices, "Off rendering preserves the near-first author index array");
    geometry.Set(true, true);
    const auto reversedIndices = geometry.indices;
    const DWORD farFirst = Capture(host, output / L"far-first.bmp");
    Check(geometry.indices == reversedIndices, "Off rendering preserves the reversed author index array");
    for (unsigned shift : {0u, 8u, 16u}) {
        const int a = int((one >> shift) & 255), b = int((nearFirst >> shift) & 255), c = int((farFirst >> shift) & 255);
        Check(a > 90 && a < 160 && std::abs(a - b) <= 2 && c > b + 35,
              "Off keeps near-first authored depth rejection; reversing source faces adds a second layer");
    }
    geometry.Set(true, false);
    Check(geometry.indices == sourceIndices, "fixture restores exact nonsequential PMD source indices and companion words");
    Capture(host, output / L"before-switch.bmp");
    const HWND oldChild = host.Child();
    host.app->TransparentSortCrossObjects() = true;
    for (auto precision : {TransparentSortPrecision::Low, TransparentSortPrecision::Standard,
                           TransparentSortPrecision::High, TransparentSortPrecision::Maximum}) {
        host.app->TransparentMaterialSortPrecision() = precision;
        Check(ValidateD3D12Native(nullptr), "validation uses the last submitted ordering after a UI setting changes");
        const SettingsSnapshot changed(*host.app);
        const DWORD sorted = Capture(host, output / (L"sorted-" + std::to_wstring(unsigned(precision)) + L".bmp"));
        Check(IsWindow(oldChild) && host.Child() == oldChild, "sorting keeps the original DX12 viewport alive");
        for (unsigned shift : {0u, 8u, 16u})
            Check(std::abs(int((sorted >> shift) & 255) - int((farFirst >> shift) & 255)) <= 2,
                  "DX12 sorts the overlapping transparent faces far first");
        Check(geometry.indices == sourceIndices, "GPU sorting keeps author indices intact");
        changed.Verify(*host.app);
    }
    // Keep sorting enabled and the exact same indices. The next slot holds
    // sorted data and must restore authored order for an opaque draw.
    geometry.materials[0].diffuse[3] = 1.f;
    Capture(host, output / L"opaque-after-sort.bmp");
    geometry.materials[0].diffuse[3] = .5f;
    Capture(host, output / L"transparent-again.bmp");
    host.app->TransparentMaterialSortPrecision() = TransparentSortPrecision::Off;
    const DWORD resumed = Capture(host, output / L"resumed-off.bmp");
    for (unsigned shift : {0u, 8u, 16u})
        Check(std::abs(int((resumed >> shift) & 255) - int((nearFirst >> shift) & 255)) <= 2,
              "returning to Off restores authored order while retaining cross-object preference");
    Check(host.app->TransparentSortCrossObjects(), "Off does not erase stored cross-object preference");
    host.app->antialiasing.initialized=true;
    host.app->antialiasing.enabled=false;
    geometry.Set(false,false);
    geometry.materials[0].diffuse[3]=1;
    Capture(host,output/L"aa-off.bmp");const auto off=pixels(output/L"aa-off.bmp");
    {
    DepthProbe depth;
    for(unsigned algorithm=0;algorithm<unsigned(antialias::Algorithm::Count);++algorithm) {
        host.app->antialiasing.enabled=true;host.app->antialiasing.algorithm=antialias::Algorithm(algorithm);
        const auto legacySamples=host.renderer->presentParameters.MultiSampleType;
        antialias::PrepareFrame(host.app.get());
        Check(host.renderer->presentParameters.MultiSampleType==legacySamples,"native AA preparation does not reset the D3D9 auxiliary device");
        const auto file=output/(L"aa-"+std::to_wstring(algorithm)+L".bmp");
        for(unsigned sample=0;sample<8;++sample)if(!RenderD3D12Native(host.app.get(),host.World()))throw std::runtime_error(D3D12NativeStatus());
        Capture(host,file);const auto filtered=pixels(file);
        Check(filtered!=off,"each enabled AA algorithm changes real GPU edge coverage");
        Check(host.Child()==oldChild,"AA selection preserves the DX12 viewport");
        depth.Verify();
    }
    host.app->antialiasing.enabled=false;
    Capture(host,output/L"aa-disabled-again.bmp");
    Check(pixels(output/L"aa-disabled-again.bmp")==off,"disabling AA restores the original unfiltered frame");
    }
    for(unsigned algorithm:{5u,8u,9u}) {
        host.app->antialiasing.enabled=true;host.app->antialiasing.algorithm=antialias::Algorithm(algorithm);
        host.app->CurrentFrame()=0;
        const auto prefix=L"temporal-"+std::to_wstring(algorithm);
        Capture(host,output/(prefix+L"-fresh.bmp"));const auto fresh=pixels(output/(prefix+L"-fresh.bmp"));
        for(unsigned i=0;i<8;++i)Check(RenderD3D12Native(host.app.get(),host.World()),"warm moving-surface history");
        geometry.bones[0].matInit[12]=1.4f;host.app->CurrentFrame()=1;
        const DWORD exposed=Capture(host,output/(prefix+L"-moved.bmp"));
        Check((exposed&0xffffff)==0,"moving geometry leaves no history at the newly exposed center");
        geometry.bones[0].matInit[12]=0;host.app->CurrentFrame()=100;
        Capture(host,output/(prefix+L"-seek.bmp"));
        Check(pixels(output/(prefix+L"-seek.bmp"))==fresh,"timeline seek discards temporal history and restarts jitter");
        host.app->viewportRender.automatic=false;host.app->viewportRender.percent=50;
        Capture(host,output/(prefix+L"-resize.bmp"));
        host.app->viewportRender.automatic=true;host.app->viewportRender.percent=100;
        Capture(host,output/(prefix+L"-restore.bmp"));
        Check(pixels(output/(prefix+L"-restore.bmp"))==fresh,"viewport resize resets history without a DX9 fallback");
    }
    MipChecks(host,geometry,output);
    SilhouetteChecks(host,geometry,output,pixels);
    std::puts("PASS optional hardware authored order, stable sorting and DX12 viewport continuity");
    return true;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    try {
#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
        if (argc == 2 && !wcscmp(argv[1], L"--object-frame")) {
            Check(ViewportModelPoseChecks() == 0, "viewport model pose");
            Check(ViewportObjectFrameChecks() == 0, "viewport object frame");
            std::puts("PASS immutable viewport object frame and retained pose");
            return 0;
        }
#endif
        const bool hullOnly=argc>=2 && !wcscmp(argv[1],L"--hull-hardware");
        const bool layersOnly=argc==2 && !wcscmp(argv[1],L"--layers-hardware");
        const bool ordinaryProjection=argc==3 && !wcscmp(argv[1],L"--projection-ordinary");
        const bool prefixProjection=argc==3 && !wcscmp(argv[1],L"--projection-prefix");
        const bool projectionOnly=ordinaryProjection || prefixProjection || (argc==3 && !wcscmp(argv[1],L"--projection-hardware"));
        const bool textureAlphaOnly=argc==3 && !wcscmp(argv[1],L"--texture-alpha-hardware");
        const bool backgroundOnly=argc==3 && !wcscmp(argv[1],L"--background-hardware");
        Check(argc == 1 || (argc == 3 && !wcscmp(argv[1],L"--hardware")) || (hullOnly && argc<=3) ||
              layersOnly || projectionOnly || textureAlphaOnly || backgroundOnly, "usage: d3d12_sort_policy_tests [--hardware DIRECTORY | "
              "--hull-hardware [DIRECTORY] | --layers-hardware | --projection-hardware DIRECTORY | --projection-ordinary DIRECTORY | --projection-prefix DIRECTORY | "
              "--texture-alpha-hardware DIRECTORY | --background-hardware DIRECTORY]");
        DefaultDesktop();
        if (projectionOnly)
            Check(SetEnvironmentVariableW(L"MMS_DX12_SHARED_PROJECTED_DEPTH", ordinaryProjection ? L"0" : prefixProjection ? L"2" : L"1") != FALSE,
                  "select projection depth policy in this test process");
        auto lifetime = std::make_unique<Host>();
        auto& host = *lifetime;
#if defined(MMD_ENABLE_DX12) && MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
        VertexHistoryChecks();
        IndexHistoryChecks();
        AlphaRangeChecks();
        ShadowBoundsHistoryChecks();
        RouteChecks(host);
        const auto output=argc==3 ? fs::path(argv[2]) : fs::current_path()/
            (L"silhouette-hull-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        const bool hardware = argc != 1 && HardwareChecks(host, output, hullOnly, layersOnly, projectionOnly, textureAlphaOnly, backgroundOnly);
        if (hardware && layersOnly) {
            auto image = std::move(host.retainedImage);
            auto expected = std::move(host.capturedPixels);
            lifetime.reset(); // Destroy the preview, window, project and rendering device owner.
            std::vector<std::uint8_t> pixels;
            bool copied = false;
            std::thread reader([&] { copied = image && image->CopyBgra(pixels); });
            reader.join();
            Check(copied && !pixels.empty() && pixels == expected,
                  "a completed camera image outlives both the project and the native renderer");
            std::puts("PASS DX12 worker reads retained pixels after project and renderer destruction");
        }
        if (argc == 1) std::puts("SKIP optional hardware: not requested");
        std::printf("PASS d3d12_sort_policy_tests %u checks; routing=passed hardware=%s\n", checks, hardware ? "passed" : "skipped");
#else
        EnableD3D12Native(true);
        Check(!RenderD3D12Native(host.app.get(), host.World()) && !ValidateD3D12Native(nullptr) && !WaitD3D12Native(),
              "DX12-disabled build keeps unavailable entry points inert");
        Check(host.Child() == nullptr, "disabled build creates no native child");
        std::printf("PASS disabled-build contract %u checks; SKIP native routing and hardware (not compiled)\n", checks);
#endif
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL d3d12_sort_policy_tests: %s (%u checks), status=%s\n", error.what(), checks, D3D12NativeStatus());
        return 1;
    }
}
