// ===========================================================================
// VA 0x00408020 - InitD3D  (original: sub_408020, 0x845 bytes)
// ===========================================================================
// Direct3D9 subsystem bootstrap, called at the top of UI creation
// (0x00466D20 @ 0x466D5B, i.e. during WM_CREATE).  The render object is
// the D3DRenderer restored in include/mikumikustudio/d3d_wrapper.hpp (original
// field offsets pinned there by static_assert on both architectures).
//
// Flow: monitor enum -> Direct3DCreate9 -> format probing (CheckDeviceType +
// CheckDepthStencilMatch 75/77/80 + multisample ladder 8/4/2/1) ->
// CreateDevice 7-attempt ladder (HAL/64 fmt22,21 -> SW/64 -> soft flags ->
// SW/64,32 -> REF/64,32) -> caps gate (VS/PS major >= 2) -> HDR RT +
// sprite + effect (res 118 SM3 / 117 SM2; technique desc 'r' check ->
// SetFloat("SKII1", 600/500)) -> aspect + PerspectiveFovLH(PI/4, aspect,
// 1.0f, 10000.0f) -> SetTransform(PROJECTION) -> render states (0x406E90)
// -> backbuffer/depth handles -> lockable capture render target.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>
#include <d3d9on12.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdint>

#include "mikumikustudio/d3d_wrapper.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/default_effect.hpp"
#include "mikumikustudio/effect_apng.hpp"
#include "mikumikustudio/effect_file_watch.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/isolated_test_desktop.hpp"
#include "mikumikustudio/legacy_mme.hpp"

#include "mikumikustudio/d3d9_resource_pool.hpp"

namespace mikumikustudio {
namespace {

// VA 0x00406E50 - fnEnum: track the largest monitor dimensions.
BOOL CALLBACK EnumMonitorsMax(HMONITOR, HDC, LPRECT rect, LPARAM lParam) {
    auto* renderer = reinterpret_cast<D3DRenderer*>(lParam);
    const std::int32_t w = rect->right - rect->left;
    const std::int32_t h = rect->bottom - rect->top;
    if (renderer->screenWidth < w)  renderer->screenWidth = w;
    if (renderer->screenHeight < h) renderer->screenHeight = h;
    return TRUE;
}

void ReleaseCom(void* object) {
    if (object == nullptr)
        return;
    reinterpret_cast<IUnknown*>(object)->Release();  // vtable slot 2
}

// Porting-era error/state dumps under MIKUMIKUSTUDIO_STATE_DUMP_DIR /
// MIKUMIKUSTUDIO_VB_DUMP_DIR (CMake option MIKUMIKUSTUDIO_DIAG, default
// OFF); the OFF stubs below keep the call sites valid and inline away to
// nothing.
#ifdef MIKUMIKUSTUDIO_DIAG
void DumpCreateDeviceFailure(const D3DPRESENT_PARAMETERS& pp,
                             const HRESULT* attempts, int attemptCount,
                             D3DFORMAT depthFormat) {
    char directory[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA(
        "MIKUMIKUSTUDIO_VB_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\d3d_create.error.txt", directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;
    std::fprintf(stream,
        "BackBuffer=%ux%u format=%u depth=%u swap=%u msaa=%u quality=%u "
        "flags=%u interval=%u\r\n",
        pp.BackBufferWidth, pp.BackBufferHeight,
        static_cast<unsigned>(pp.BackBufferFormat),
        static_cast<unsigned>(depthFormat),
        static_cast<unsigned>(pp.SwapEffect),
        static_cast<unsigned>(pp.MultiSampleType), pp.MultiSampleQuality,
        pp.Flags, pp.PresentationInterval);
    for (int index = 0; index < attemptCount; ++index)
        std::fprintf(stream, "attempt[%d]=0x%08X\r\n", index,
                     static_cast<unsigned>(attempts[index]));
    std::fclose(stream);
}

void DumpEffectStatus(bool haveD3dx, int vsMajor, int psMajor,
                      int maxTexW, int maxTexH, D3DRenderer* renderer) {
    char directory[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA(
        "MIKUMIKUSTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;
    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\effect_create.status.txt",
                  directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;
    std::fprintf(stream,
        "d3dx=%d vs=%d ps=%d max=%dx%d capable=%u rt=%p surface=%p "
        "depth=%p effect=%p\r\n",
        haveD3dx ? 1 : 0, vsMajor, psMajor, maxTexW, maxTexH,
        renderer->postProcessEnabled,
        renderer->hdrTexture, renderer->shadowSurface,
        renderer->shadowDepthSurface, renderer->effect);
    std::fclose(stream);
}
#else
inline void DumpCreateDeviceFailure(const D3DPRESENT_PARAMETERS&,
                                    const HRESULT*, int, D3DFORMAT) {}
inline void DumpEffectStatus(bool, int, int, int, int, D3DRenderer*) {}
#endif

void SelectPresentationFormats(IDirect3D9& factory, UINT adapter, D3DPRESENT_PARAMETERS& pp) {
    const auto type = D3DDEVTYPE_HAL;
    const auto display = D3DFMT_X8R8G8B8;
    pp.BackBufferFormat = SUCCEEDED(factory.CheckDeviceType(adapter, type, display, D3DFMT_A8R8G8B8, pp.Windowed))
        ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    for (auto depth : {D3DFMT_D24S8, D3DFMT_D24X8}) {
        if (SUCCEEDED(factory.CheckDepthStencilMatch(adapter, type, display, pp.BackBufferFormat, depth))) {
            pp.AutoDepthStencilFormat = depth;
            break;
        }
    }
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    pp.MultiSampleQuality = 0;
    for (auto samples : {D3DMULTISAMPLE_8_SAMPLES, D3DMULTISAMPLE_4_SAMPLES,
                         D3DMULTISAMPLE_2_SAMPLES, D3DMULTISAMPLE_NONMASKABLE}) {
        DWORD colorLevels = 0, depthLevels = 0;
        if (SUCCEEDED(factory.CheckDeviceMultiSampleType(adapter, type, pp.BackBufferFormat,
                          pp.Windowed, samples, &colorLevels)) &&
            SUCCEEDED(factory.CheckDeviceMultiSampleType(adapter, type, pp.AutoDepthStencilFormat,
                          pp.Windowed, samples, &depthLevels))) {
            const DWORD levels = (std::min)(colorLevels, depthLevels);
            pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
            pp.MultiSampleType = samples;
            pp.MultiSampleQuality = levels ? levels - 1 : 0;
            break;
        }
    }
}

// WDDM can reject a legacy windowed swap chain on a non-input desktop while
// accepting an Ex device on the same hardware. If MME owns device creation,
// the fallback must go through its bridge as well.
bool TryIsolatedDevice(IDirect3D9*& factory, D3DRenderer& renderer, UINT adapter, HWND window,
                       const D3DPRESENT_PARAMETERS& preferred, D3DPRESENT_PARAMETERS& pp) {
    if (!isolated_test_desktop::active) return false;
    const bool on12 = plugins::MmeOn12Attempting();
    wchar_t enabled[2]{};
    if (!on12 && LegacyMmeLoaded() &&
        GetEnvironmentVariableW(L"MMS_TEST_CLASSIC_DX9_EXPORT", enabled, 2) == 1 && enabled[0] == L'1') {
        using MakeFactory = IDirect3D9* (WINAPI*)(HWND);
        const auto bridge = LegacyMmeHackModule();
        const auto make = bridge ? reinterpret_cast<MakeFactory>(
            GetProcAddress(bridge, "MMSCreateIsolatedClassicFactory")) : nullptr;
        auto* classic = make ? make(window) : nullptr;
        if (!classic) return false;
        auto options = preferred;
        SelectPresentationFormats(*classic, adapter, options);
        const auto hr = classic->CreateDevice(adapter, D3DDEVTYPE_HAL, window,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &options, &renderer.device);
        runtime_log::Trace("TEST_UI non-input desktop native classic DX9 export device hr=%08lx", static_cast<unsigned long>(hr));
        if (FAILED(hr)) {
            classic->Release();
            return false;
        }
        D3DADAPTER_IDENTIFIER9 actual{};
        if (SUCCEEDED(classic->GetAdapterIdentifier(adapter, 0, &actual)))
            runtime_log::Trace("TEST_UI classic DX9 adapter=%s vendor=%04x device=%04x ordinal=%u",
                               actual.Description, actual.VendorId, actual.DeviceId, adapter);
        factory->Release();
        renderer.d3d9 = factory = classic;
        renderer.presentParameters = pp = options;
        renderer.backbufferFormat = options.BackBufferFormat;
        renderer.d3dInitialized = options.AutoDepthStencilFormat == D3DFMT_D24S8;
        renderer.multisampleAvailable = options.MultiSampleType != D3DMULTISAMPLE_NONE;
        return true;
    }
    using WrapFactory = IDirect3D9* (WINAPI*)(IDirect3D9*);
    WrapFactory wrap = nullptr;
    if (on12 || LegacyMmeLoaded()) {
        const auto bridge = LegacyMmeHackModule();
        if (bridge) wrap = reinterpret_cast<WrapFactory>(GetProcAddress(bridge, "MMSWrapIsolatedMmeFactoryV1"));
        if (!wrap) {
            runtime_log::Write("Isolated D3D9Ex fallback unavailable: active MME bridge lacks MMSWrapIsolatedMmeFactoryV1");
            return false;
        }
    }
    const auto module = GetModuleHandleW(L"d3d9.dll");
    IDirect3D9Ex* ex = nullptr;
    if (on12) {
        const auto create = module ? reinterpret_cast<PFN_Direct3DCreate9On12Ex>(
            GetProcAddress(module, "Direct3DCreate9On12Ex")) : nullptr;
        // Use the same default-device override as the bridge's non-Ex factory.
        D3D9ON12_ARGS overrideArgs{};
        overrideArgs.Enable9On12 = TRUE;
        const HRESULT result = create ? create(D3D_SDK_VERSION, &overrideArgs, 1, &ex) : E_NOINTERFACE;
        runtime_log::Trace("TEST_UI isolated Direct3DCreate9On12Ex=0x%08lx", static_cast<unsigned long>(result));
        if (FAILED(result) || !ex) return false;
    } else {
        const auto create = module ? reinterpret_cast<decltype(&Direct3DCreate9Ex)>(
            GetProcAddress(module, "Direct3DCreate9Ex")) : nullptr;
        if (!create || FAILED(create(D3D_SDK_VERSION, &ex))) return false;
    }
    IDirect3D9* replacement = wrap ? wrap(ex) : ex;
    if (!replacement) { ex->Release(); return false; }
    auto candidate = preferred;
    // A factory on the non-input desktop may reject formats supported by
    // the Ex factory that will actually create the device.
    SelectPresentationFormats(*replacement, adapter, candidate);
    const auto createDevice = [&] {
        candidate.Flags = 0;
        candidate.SwapEffect = D3DSWAPEFFECT_DISCARD;
        return replacement->CreateDevice(adapter, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                &candidate, &renderer.device);
    };
    auto result = createDevice();
    if (FAILED(result)) {
        candidate = preferred;
        result = createDevice();
    }
    if (FAILED(result)) {
        candidate = pp;
        result = createDevice();
    }
    runtime_log::Trace("TEST_UI isolated %s CreateDevice=0x%08lx color=%u depth=%u samples=%u quality=%lu",
        on12 ? "D3D9On12Ex" : "D3D9Ex", static_cast<unsigned long>(result), unsigned(candidate.BackBufferFormat),
        unsigned(candidate.AutoDepthStencilFormat), unsigned(candidate.MultiSampleType), candidate.MultiSampleQuality);
    if (FAILED(result)) { replacement->Release(); return false; }
    factory->Release();
    renderer.d3d9 = factory = replacement;
    processor::RecordCreatedExAdapter(ex, adapter);
    isolatedExDevice.store(renderer.device, std::memory_order_relaxed);
    renderer.presentParameters = pp = candidate;
    renderer.backbufferFormat = candidate.BackBufferFormat;
    renderer.d3dInitialized = candidate.AutoDepthStencilFormat == D3DFMT_D24S8;
    renderer.multisampleAvailable = candidate.MultiSampleType != D3DMULTISAMPLE_NONE;
    return true;
}
}  // namespace

bool InitD3D(MMDApp* app, HWND hwnd, bool english, HMODULE hModule) {
    app->samplerDefaults = {};
    D3DRenderer* r = app->Renderer();                               // 657092
    if (r == nullptr)
        return false;
    // d3dx9_32.dll is a load-time import in the original (exe would not
    // start without it); the port treats it as optional - the SM3/effect
    // path is skipped when absent instead of failing device creation.
    auto* d3dx = &d3dx::Get();
    const bool haveD3dx = d3dx->Load();

    r->hwnd = hwnd;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorsMax,
                        reinterpret_cast<LPARAM>(r));

    isolatedExDevice.store(nullptr, std::memory_order_relaxed);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION /*0x20*/);
    if (!d3d && plugins::MmeOn12Attempting()) {
        if (!plugins::FallBackMmeOn12(MMS_MME_ON12_FACTORY_FAILED)) return false;
        d3d = Direct3DCreate9(D3D_SDK_VERSION);
    }
    r->d3d9 = d3d;
    if (d3d == nullptr) {
        runtime_log::Write("Direct3DCreate9 failed");
        if (!runtime_log::ErrorDialogsEnabled()) return false;
        MessageBoxA(hwnd,
            english ? "DirectX9 is not installed in your PC!!\nPlease install it if you want."
                    : "DirectX\x82\xCC\x83\x6F\x81\x5B\x83\x57\x83\x87"
                      "\x83\x93\x39\x82\xAA\x83\x43\x83\x93\x83\x58"
                      "\x83\x67\x81\x5B\x83\x8B\x82\xB3\x82\xEA\x82"
                      "\xC4\x82\xA2\x82\xDC\x82\xB9\x82\xF1\x0A\x8D"
                      "\xC5\x90\x56\x82\xCC\x44\x69\x72\x65\x63\x74"
                      "\x58\x82\xF0\x83\x70\x83\x73\x83\x52\x83\x93"
                      "\x82\xC9\x83\x43\x83\x93\x83\x58\x83\x67\x81"
                      "\x5B\x83\x8B\x82\xB5\x82\xC4\x89\xBA\x82\xB3"
                      "\x82\xA2",  // x64 0x7FF7CB54A338

            "Direct3D::Init", MB_OK);
        return false;
    }

    // back-buffer format preference: A8R8G8B8(21) unless unsupported -> X8R8G8B8(22)
    // Every probe and the creation ladder below run on the adapter the
    // processor policy resolved.  The device is still created through the
    // original Direct3DCreate9 path so MME keeps observing the D3DX imports
    // it rewrites; only the adapter ordinal is decided here.
    std::wstring processorError;
    const unsigned adapterOrdinal = processor::ResolveRenderer(
        d3d, processor::Active().renderer, processorError);
    if (processor::ActualRenderer().fellBack)
        runtime_log::Write("D3D9 renderer adapter fallback: %ls",
                           processorError.c_str());
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = r->screenWidth;
    pp.BackBufferHeight = r->screenHeight;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    SelectPresentationFormats(*d3d, adapterOrdinal, pp);
    r->presentParameters = pp;
    r->backbufferFormat = pp.BackBufferFormat;
    r->d3dInitialized = pp.AutoDepthStencilFormat == D3DFMT_D24S8;
    r->multisampleAvailable = pp.MultiSampleType != D3DMULTISAMPLE_NONE;
    const auto preferred = pp;

    // CreateDevice ladder: HAL/64 fmt22, HAL/64 fmt21, (soft flags) HAL/64,
    // HAL/32, REF/64, REF/32 - exactly the original retry sequence.
    IDirect3DDevice9** deviceSlot = &r->device;
    HRESULT attempts[7]{};
    int attemptCount = 0;
    D3DDEVTYPE createdType = D3DDEVTYPE_HAL;
    const auto createDevice = [&](D3DDEVTYPE type, DWORD behavior) {
        const HRESULT result = d3d->CreateDevice(
            adapterOrdinal, type, hwnd, behavior, &pp, deviceSlot);
        attempts[attemptCount++] = result;
        if (SUCCEEDED(result)) createdType = type;
        return result;
    };
    const auto retryDx9 = [&](uint32_t reason) {
        if (r->device) r->device->Release();
        r->device = nullptr;
        d3d->Release(); r->d3d9 = nullptr;
        if (!plugins::FallBackMmeOn12(reason)) return false;
        return InitD3D(app, hwnd, english, hModule);
    };
    HRESULT hr = createDevice(D3DDEVTYPE_HAL, 0x40 /*HARDWARE VP*/);
    if (FAILED(hr)) {
        r->backbufferFormat = static_cast<D3DFORMAT>(22);
        r->presentParameters.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        hr = createDevice(D3DDEVTYPE_HAL, 0x40);
        if (FAILED(hr)) {
            r->backbufferFormat = static_cast<D3DFORMAT>(21);
            r->presentParameters.BackBufferFormat = D3DFMT_A8R8G8B8;
            pp.BackBufferFormat = D3DFMT_A8R8G8B8;
            pp.SwapEffect = static_cast<D3DSWAPEFFECT>(3);
            pp.MultiSampleType = D3DMULTISAMPLE_NONE;
            pp.MultiSampleQuality = 0;
            pp.Flags = 1;                        // lockable back buffer
            r->multisampleAvailable = 0;
            hr = createDevice(D3DDEVTYPE_HAL, 0x40);
            if (FAILED(hr)) {
                r->backbufferFormat = static_cast<D3DFORMAT>(22);
                r->presentParameters.BackBufferFormat = D3DFMT_X8R8G8B8;
                pp.BackBufferFormat = D3DFMT_X8R8G8B8;
                hr = createDevice(D3DDEVTYPE_HAL, 0x40);
                if (FAILED(hr)) {
                    hr = createDevice(D3DDEVTYPE_HAL,
                                      0x20 /*SOFTWARE VP*/);
                    if (FAILED(hr) && plugins::MmeOn12Attempting()) {
                        if (!TryIsolatedDevice(d3d, *r, adapterOrdinal, hwnd, preferred, pp))
                            return retryDx9(MMS_MME_ON12_DEVICE_FAILED);
                        hr = S_OK;
                    }
                    if (FAILED(hr)) {
                        hr = createDevice(D3DDEVTYPE_REF, 0x40);
                        if (FAILED(hr)) {
                            hr = createDevice(D3DDEVTYPE_REF, 0x20);
                            if (FAILED(hr) && !TryIsolatedDevice(d3d, *r, adapterOrdinal, hwnd, preferred, pp)) {
                                DumpCreateDeviceFailure(
                                    pp, attempts, attemptCount,
                                    r->presentParameters
                                        .AutoDepthStencilFormat);
                                runtime_log::Write("Direct3D CreateDevice failed: hr=0x%08lx adapter=%u attempts=%d",
                                                   static_cast<unsigned long>(hr), adapterOrdinal, attemptCount);
                                if (runtime_log::ErrorDialogsEnabled())
                                    MessageBoxA(hwnd, "CreateDevice Failed!", "Direct3D::Init", MB_OK);
                                // Nothing runs on any adapter: report the
                                // failure so no preselected GPU is displayed
                                // as running.
                                processor::RecordDeviceResult(
                                    false, false,
                                    L"CreateDevice failed on the resolved adapter (see runtime log)");
                                // r->d3d9 held the object just released; leaving
                                // it dangling would cause a second Release in
                                // a later teardown (shutdown_cleanup.cpp's
                                // ReleaseSlot), so clear it here.
                                // Defect RB-09.
                                d3d->Release();
                                r->d3d9 = nullptr;
                                return false;
                            }
                        }
                    }
                }
            }
        }
    }
    IDirect3DDevice9* device = r->device;
    if (plugins::MmeOn12Attempting()) {
        if (!plugins::ConfirmMmeOn12Device(device)) return retryDx9(MMS_MME_ON12_CONFIRMATION_FAILED);
    } else plugins::RecordMmeDx9Device();
    runtime_log::Write("MME_BACKEND %s", plugins::MmeRenderReason());
    runtime_log::Trace("MME_BACKEND %s", plugins::MmeRenderReason());
    // MME is now loaded by its D3D proxy. Verify/install once before resources
    // can be lost; unknown MME builds continue without the compatibility fix.
    InstallEffectApngCompatibility();
    effect_file_watch::Install();
    // Report what actually runs: a REF/D3DDEVTYPE_SW success is the software
    // rasterizer, which makes a FollowRenderer MMV resolve to the CPU mode.
    processor::RecordDeviceResult(true, createdType != D3DDEVTYPE_HAL,
                                  std::wstring());

    // Device capabilities use the SDK structure rather than decompiler offsets.
    D3DCAPS9 caps;
    if (FAILED(device->GetDeviceCaps(&caps)))
        return true;                       // original proceeds regardless
    r->shaderModelCaps =
        static_cast<std::int32_t>(caps.MaxAnisotropy);
    // The original stack-local labels are displaced by one dword around
    // GetDeviceCaps.  The actual fields consumed at 0x4084DA..0x408533 are
    // MaxTextureWidth/Height and the VS/PS version dwords.  Reading the
    // apparent Hex-Rays offsets (+5C/+60, +C8/+D0) instead selects
    // MaxTextureHeight/MaxVolumeExtent and, critically,
    // MaxVertexShaderConst/PixelShader1xMaxValue.  On modern hardware that
    // produces the observed bogus gate values VS=1, PS=224 and disables the
    // complete effect/reflection renderer.
    const std::int32_t maxTexW = static_cast<std::int32_t>(
        caps.MaxTextureWidth);
    const std::int32_t maxTexH = static_cast<std::int32_t>(
        caps.MaxTextureHeight);
    r->maxTextureWidth = maxTexW;
    r->maxTextureHeight = maxTexH;
    // BYTE1 of caps dwords +0xC8/+0xD0 = VS/PS major version gates
    const int vsMajor = (caps.VertexShaderVersion >> 8) & 0xFF;
    const int psMajor = (caps.PixelShaderVersion >> 8) & 0xFF;

    if (haveD3dx && vsMajor >= 2 && psMajor >= 2) {
        r->postProcessEnabled = 1;
        std::int32_t rtW = maxTexW, rtH = maxTexH;
        if (rtW > 2048) rtW = 2048;
        if (rtH > 2048) rtH = 2048;
        r->renderTargetWidth = rtW;
        r->renderTargetHeight = rtH;

        if (SUCCEEDED(d3dx->createTexture(device, rtW, rtH, 1,
                                          D3DUSAGE_RENDERTARGET /*1*/,
                                          static_cast<D3DFORMAT>(114) /*A16B16G16R16F*/,
                                          D3DPOOL_DEFAULT /*0*/, &r->hdrTexture))) {
            // sprite texture from the embedded PNG (res 0x67)
            HRSRC res = FindResourceA(hModule, MAKEINTRESOURCEA(0x67), "PNG");
            DWORD size = SizeofResource(nullptr, res);
            HGLOBAL glob = LoadResource(hModule, res);
            void* data = LockResource(glob);
            d3dx->fromMemEx(device, data, size, UINT(-1), UINT(-1), 1, 0,
                            D3DFMT_UNKNOWN, SceneResourcePool(device), DWORD(-1),
                            DWORD(-1), 0, nullptr, nullptr,
                            &r->spriteTexture);
            IDirect3DSurface9** spriteSurf = &r->shadowSurface;
            r->hdrTexture->GetSurfaceLevel(0, spriteSurf);

            IDirect3DSurface9** shadowDepth = &r->shadowDepthSurface;
            if (FAILED(device->CreateDepthStencilSurface(
                    rtW, rtH, static_cast<D3DFORMAT>(77) /*D24X8*/,
                    D3DMULTISAMPLE_NONE, 0, FALSE, shadowDepth, nullptr))) {
                if (*spriteSurf) { (*spriteSurf)->Release(); *spriteSurf = nullptr; }
                if (r->hdrTexture) { r->hdrTexture->Release(); r->hdrTexture = nullptr; }
            } else {
                r->shaderModel3 = vsMajor >= 3 && psMajor >= 3 ? 1 : 0;
                const int resource = r->shaderModel3 ? 118 : 117;
                if (!QueueDefaultEffect(r, resource))
                    r->postProcessEnabled = 0;
            }
        }
        if (!r->shadowSurface || !r->shadowDepthSurface)
            r->postProcessEnabled = 0;
    }
    DumpEffectStatus(haveD3dx, vsMajor, psMajor, maxTexW, maxTexH, r);

    // aspect + projection: PerspectiveFovLH(PI/4, aspect, 1.0f, 10000.0f)
    const float aspect = static_cast<float>(
        static_cast<double>(r->screenWidth) /
        static_cast<double>(r->screenHeight));
    r->aspectRatio = aspect;
    if (haveD3dx) {
        d3dx::D3DXMATRIXF proj;
        d3dx->perspectiveFovLH(&proj, 0.7853981852531433f /*PI/4, 0x529698*/,
                               aspect, 1.0f, 10000.0f /*0x529618*/);
        device->SetTransform(D3DTS_PROJECTION /*3*/,
                             reinterpret_cast<const D3DMATRIX*>(&proj));
    }

    InitRenderStates(app, true);                                   // 0x406E90

    r->viewScale = 1.0f;
    device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO,
                          &r->backbufferSurface);
    device->GetDepthStencilSurface(&r->depthStencilSurface);

    if (r->multisampleAvailable == 0 &&
        device->CreateRenderTarget(
            r->screenWidth, r->screenHeight,
            r->backbufferFormat,
            D3DMULTISAMPLE_NONE, 0, TRUE /*lockable*/,
            &r->captureSurface, nullptr) != D3D_OK)
        r->multisampleAvailable = 1;

    if (r->stereoEnabled != 0 &&
        ProbeStereo3D(device, reinterpret_cast<unsigned char*>(
                                  &r->stereoHandle)))
        r->stereoEnabled = 0;
    return true;
}

}  // namespace mikumikustudio
