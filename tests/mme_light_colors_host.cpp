#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <filesystem>
#include <wrl/client.h>

#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/default_effect.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/runtime_log.hpp"

extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 1;
}

namespace {

using namespace mikumikustudio;

void SetScene(MMDApp& app, bool shader, bool zplot = false, bool modulationTransition = false,
              bool accessoryLast = false, bool zeroAccessory = false)
{
    app.EditMode() = ViewportEditMode::Camera;
    app.GroundGridEnabled() = false;
    app.FpsOverlayEnabled() = false;
    app.GroundShadowEnabled() = true;
    app.ProjectedShadowBlendEnabled() = false;
    app.SetProjectedShadowAmbient(.25f);
    if (accessoryLast) app.state.accessoryRenderSplitOrder = 0;

    const float rgb[]{.12f, .55f, .8f};
    for (int i = 0; i < 3; ++i) {
        if (auto* keys = app.LightKeys()) keys[0].color[i] = rgb[i];
        app.LightColor()[i] = rgb[i];
    }
    app.ApplyTimelineLightState();
    app.SceneLight().Diffuse = {.125f, .375f, .625f, .23f};
    app.SceneLight().Ambient.a = .31f;
    app.SceneLight().Specular.a = .42f;
    app.Renderer()->device->SetLight(0, &app.SceneLight());

    const int shadowMode = zplot ? 1 : shader ? 2 : 0;
    app.SelfShadowMode() = shadowMode;
    app.state.selfShadowEnabled = shader;
    app.state.characterTransparentMode = shader && !zplot;
    if (auto* keys = app.ShadowKeys()) keys[0].mode = shadowMode;
    if (auto* model = app.ModelSlot(0)) {
        mdl::Mdl(model)->toonFlag = 1;
        if (mdl::Mdl(model)->morphCount) {
            const float weight = zplot ? 0.f : shader ? 1.f : .25f;
            mdl::Morphs(model)[0].value = weight;
            mdl::MorphKeys(model)[0].value = weight;
        }
    }
    if (auto* accessory = app.AccessorySlot(0)) {
        accessory->scale = zeroAccessory ? 0.f : .1f;
        accessory->shadowEnabled = !modulationTransition;
        accessory->additiveBlend = !zplot;
        if (zplot) accessory->position[0] = 2.f;
        if (auto* keys = app.AccessoryKeys(0)) {
            keys[0].scale = accessory->scale;
            keys[0].shadowEnabled = !modulationTransition;
            if (zplot) keys[0].position[0] = 2.f;
        }
    }
}

bool Capture(MMDApp& app, bool dx12, const wchar_t* path)
{
    if (dx12) {
        const bool saved = ValidateD3D12Native(path);
        std::printf("DX12 validation saved=%d status=%s\n", saved, D3D12NativeStatus());
        return saved;
    }

    IDirect3DSurface9* target = nullptr;
    if (FAILED(app.Renderer()->device->GetRenderTarget(0, &target))) return false;
    auto& api = d3dx::Get();
    api.Load();
    const auto bounds = app.ViewportRect();
    const auto result = api.saveSurfaceToFileW(path, 0, target, nullptr, &bounds);
    target->Release();
    return SUCCEEDED(result);
}

// The hidden test host owns the DX9 device. Fail one allocation on its render thread.
struct Dx9AllocationFault {
    using Allocate = HRESULT (WINAPI*)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT,
        D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
    static Dx9AllocationFault* active;

    IDirect3DDevice9* device;
    bool offscreenDepth;
    DWORD thread = GetCurrentThreadId();
    Allocate* slot = nullptr;
    Allocate original = nullptr;
    UINT_PTR dialogTimer = 0;
    unsigned failures = 0;
    unsigned resetDialogs = 0;

    Dx9AllocationFault(IDirect3DDevice9* target, bool depth) : device(target), offscreenDepth(depth) {}

    bool Install() {
        auto* vtable = *reinterpret_cast<Allocate**>(device);
        auto* entry = &vtable[offscreenDepth ? 29 : 28];  // CreateDepthStencilSurface / CreateRenderTarget
        DWORD protection = 0;
        if (!VirtualProtect(entry, sizeof(*entry), PAGE_READWRITE, &protection)) return false;
        slot = entry;
        original = *entry;
        active = this;
        *entry = CreateSurface;
        DWORD previous = 0;
        if (!VirtualProtect(entry, sizeof(*entry), protection, &previous)) return false;
        dialogTimer = SetTimer(nullptr, 0, USER_TIMER_MINIMUM, CheckDialogs);
        return dialogTimer != 0;
    }

    ~Dx9AllocationFault() {
        if (dialogTimer) KillTimer(nullptr, dialogTimer);
        if (!slot) return;
        DWORD protection = 0;
        if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection)) std::abort();
        *slot = original;
        DWORD previous = 0;
        if (!VirtualProtect(slot, sizeof(*slot), protection, &previous)) std::abort();
        active = nullptr;
    }

    static HRESULT WINAPI CreateSurface(IDirect3DDevice9* device, UINT width, UINT height,
        D3DFORMAT format, D3DMULTISAMPLE_TYPE samples, DWORD quality, BOOL flag,
        IDirect3DSurface9** output, HANDLE* shared) {
        auto& fault = *active;
        const bool match = fault.offscreenDepth ? width == 63 && height == 47 && format == D3DFMT_D24S8 :
            width == 16 && height == 16 && format == D3DFMT_X8R8G8B8;
        if (device == fault.device && GetCurrentThreadId() == fault.thread && match && !fault.failures) {
            ++fault.failures;
            if (output) *output = nullptr;
            return E_OUTOFMEMORY;
        }
        return fault.original(device, width, height, format, samples, quality, flag, output, shared);
    }

    static BOOL CALLBACK CloseResetDialog(HWND hwnd, LPARAM context) {
        wchar_t title[32]{};
        GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)));
        if (wcscmp(title, L"MikuMikuEffect") != 0) return TRUE;
        auto& fault = *reinterpret_cast<Dx9AllocationFault*>(context);
        if (!PostMessageW(hwnd, WM_CLOSE, 0, 0)) return TRUE;
        ++fault.resetDialogs;
        KillTimer(nullptr, fault.dialogTimer);
        fault.dialogTimer = 0;
        return FALSE;
    }

    static void CALLBACK CheckDialogs(HWND, UINT, UINT_PTR timer, DWORD) {
        if (active && timer == active->dialogTimer)
            EnumThreadWindows(active->thread, CloseResetDialog, reinterpret_cast<LPARAM>(active));
    }
};

Dx9AllocationFault* Dx9AllocationFault::active = nullptr;

bool CaptureZPlot(MMDApp& app, const wchar_t* path)
{
    auto* target = app.Renderer()->shadowSurface;
    auto& api = d3dx::Get();
    return target && api.Load() && SUCCEEDED(api.saveSurfaceToFileW(path, 4, target, nullptr, nullptr));
}

bool CaptureOffscreenClear(MMDApp& app, const std::filesystem::path& path)
{
    using Microsoft::WRL::ComPtr;
    auto& device = *app.Renderer()->device;
    ComPtr<IDirect3DSurface9> scene, sceneDepth, color, depth;
    ComPtr<IDirect3DStateBlock9> state;
    D3DVIEWPORT9 viewport{};
    if (FAILED(device.GetRenderTarget(0, &scene)) || FAILED(device.GetDepthStencilSurface(&sceneDepth)) ||
        FAILED(device.GetViewport(&viewport)) || FAILED(device.CreateStateBlock(D3DSBT_ALL, &state)) ||
        FAILED(device.CreateRenderTarget(64, 64, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &color, nullptr)) ||
        FAILED(device.CreateDepthStencilSurface(64, 64, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &depth, nullptr)))
        return false;
    struct Restore {
        IDirect3DDevice9& device;
        IDirect3DSurface9* color;
        IDirect3DSurface9* depth;
        IDirect3DStateBlock9& state;
        D3DVIEWPORT9 viewport;
        ~Restore() {
            device.SetDepthStencilSurface(nullptr);
            device.SetRenderTarget(0, color);
            device.SetDepthStencilSurface(depth);
            state.Apply();
            device.SetViewport(&viewport);
        }
    } restore{device, scene.Get(), sceneDepth.Get(), *state.Get(), viewport};
    constexpr DWORD flags = D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL;
    const D3DRECT rect{8, 8, 48, 40};
    if (FAILED(device.SetDepthStencilSurface(nullptr)) || FAILED(device.SetRenderTarget(0, color.Get())) ||
        FAILED(device.SetDepthStencilSurface(depth.Get())) ||
        FAILED(device.Clear(0, nullptr, flags, D3DCOLOR_XRGB(10,20,30), .25f, 0)) ||
        FAILED(plugins::ClearDx9Offscreen(&app, &device, 1, &rect, flags, D3DCOLOR_XRGB(32,64,224), .75f, 33)) ||
        FAILED(device.BeginScene())) return false;

    const auto set = [&](D3DRENDERSTATETYPE key, DWORD value) { device.SetRenderState(key, value); };
    device.SetVertexShader(nullptr);
    device.SetPixelShader(nullptr);
    device.SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device.SetTexture(0, nullptr);
    device.SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device.SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device.SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    set(D3DRS_COLORWRITEENABLE, 15);
    set(D3DRS_CULLMODE, D3DCULL_NONE);
    set(D3DRS_ALPHATESTENABLE, FALSE);
    set(D3DRS_ALPHABLENDENABLE, FALSE);
    set(D3DRS_SCISSORTESTENABLE, FALSE);
    set(D3DRS_ZWRITEENABLE, FALSE);
    set(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    set(D3DRS_ZENABLE, TRUE);
    set(D3DRS_STENCILENABLE, FALSE);
    const auto draw = [&](float left, float right, float z, D3DCOLOR marker) {
        struct Vertex { float x, y, z, w; D3DCOLOR color; };
        const Vertex vertices[]{ {left,0,z,1,marker}, {right,0,z,1,marker},
                                 {left,64,z,1,marker}, {right,64,z,1,marker} };
        return device.DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(Vertex));
    };
    const auto depthPass = draw(8, 20, .5f, D3DCOLOR_XRGB(80,220,32));
    const auto depthFail = draw(20, 28, .875f, D3DCOLOR_XRGB(220,32,80));
    set(D3DRS_ZENABLE, FALSE);
    set(D3DRS_STENCILENABLE, TRUE);
    set(D3DRS_STENCILFUNC, D3DCMP_EQUAL);
    set(D3DRS_STENCILMASK, 0xff);
    set(D3DRS_STENCILREF, 33);
    set(D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
    set(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
    set(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
    const auto stencilPass = draw(32, 44, .5f, D3DCOLOR_XRGB(220,180,32));
    const auto ended = device.EndScene();
    auto& api = d3dx::Get();
    return SUCCEEDED(depthPass) && SUCCEEDED(depthFail) && SUCCEEDED(stencilPass) && SUCCEEDED(ended) &&
        api.Load() && SUCCEEDED(api.saveSurfaceToFileW(path.c_str(), 0, color.Get(), nullptr, nullptr));
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    using namespace mikumikustudio;
    const bool writeProject = (argc == 5 || argc == 6) && wcscmp(argv[1], L"write") == 0;
    const bool renderProject = (argc == 6 || argc == 7) && wcscmp(argv[1], L"render") == 0;
    if (!writeProject && !renderProject) return 2;
    const bool dx12 = renderProject && wcscmp(argv[4], L"dx12") == 0;
    const bool shader = renderProject && wcscmp(argv[5], L"shader") == 0;
    const bool zplot = renderProject && argc == 7 && wcscmp(argv[6], L"zplot") == 0;
    const bool modulationTransition = renderProject && argc == 7 && wcscmp(argv[6], L"modulation-transition") == 0;
    const bool groundFirst = renderProject && argc == 7 && wcscmp(argv[6], L"ground-first") == 0;
    const bool depthCarrier = renderProject && argc == 7 && wcscmp(argv[6], L"depth-carrier") == 0;
    const bool firstFrame = renderProject && argc == 7 && wcscmp(argv[6], L"first-frame") == 0;
    const bool captureSequence = renderProject && argc == 7 && wcscmp(argv[6], L"sequence") == 0;
    const bool retryMsaa = renderProject && argc == 7 && wcscmp(argv[6], L"retry-msaa") == 0;
    const bool switchBackend = renderProject && argc == 7 && wcscmp(argv[6], L"switch") == 0;
    const bool switchBackground = renderProject && argc == 7 && wcscmp(argv[6], L"background-switch") == 0;
    const bool zeroAccessory = renderProject && argc == 7 && wcscmp(argv[6], L"zero-accessory") == 0;
    const bool failDepth = renderProject && argc == 7 && wcscmp(argv[6], L"reset-fail-depth") == 0;
    const bool failProbe = renderProject && argc == 7 && wcscmp(argv[6], L"reset-fail-probe") == 0;
    const bool resetControl = renderProject && argc == 7 && wcscmp(argv[6], L"reset-control") == 0;
    const bool testReset = failDepth || failProbe || resetControl;
    const bool initFault = renderProject && argc == 7 && wcscmp(argv[6], L"init-fail") == 0;
    const bool initControl = renderProject && argc == 7 && wcscmp(argv[6], L"init-control") == 0;
    const bool initNoStock = renderProject && argc == 7 && wcscmp(argv[6], L"init-no-stock") == 0;
    const bool testDevice = testReset || initFault || initControl || initNoStock;
    const bool testBackground = GetEnvironmentVariableW(L"MMS_TEST_DX9_BACKGROUND", nullptr, 0) != 0;
    if (renderProject && ((!dx12 && wcscmp(argv[4], L"dx9") != 0) ||
                          (!shader && wcscmp(argv[5], L"fixed") != 0))) return 2;
    if ((switchBackend || retryMsaa) && (!dx12 || shader)) return 2;
    if (switchBackground && (dx12 || shader)) return 2;
    if (testDevice && (dx12 || shader)) return 2;
    if (renderProject && argc == 7 && !switchBackend && !retryMsaa && !switchBackground && !testDevice && !((groundFirst || firstFrame || captureSequence || zeroAccessory) ? !shader :
        shader && (depthCarrier || modulationTransition || (zplot && !dx12))))
        return 2;

    runtime_log::Initialize();
    // Adapter discovery creates D3D12 devices before the capture renderer starts.
    if (dx12) {
        Microsoft::WRL::ComPtr<ID3D12Debug> debug;
        if (FAILED(graphics_runtime::GetDebugInterface(IID_PPV_ARGS(&debug)))) return 5;
        debug->EnableDebugLayer();
    }
    std::wstring error;
    if (!processor::Initialize(error)) return 3;
    auto app = std::make_unique<MMDApp>();
    g_Block = app.get();
    app->state = MMDAppState{};
    app->InitDefaults();
    plugins::SelectMmeRenderBackend(dx12);
    if (dx12 && GetEnvironmentVariableW(L"MMS_TEST_DX12_WARP", nullptr, 0)) EnableD3D12Cpu(true);
    EnableD3D12Native(dx12, dx12);
    if (renderProject && wcscpy_s(app->EnvFileName(), 256, argv[2]) != 0) return 2;
    if (!InitMainWindowAndD3D(app.get(), GetModuleHandleW(nullptr), SW_HIDE)) return 4;

    const auto renderFrames = [&](int count, bool native12) {
        for (int frame = 0; frame < count; ++frame) {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            SetScene(*app, shader && (!modulationTransition || frame < 4), zplot, modulationTransition,
                groundFirst || depthCarrier || firstFrame, zeroAccessory);
            if (testBackground) app->GroundGridEnabled() = true;
            app->MessageSeen() = 10;
            app->DeltaTime() = 1.f / 30;
            FrameDriver(app.get());
            if (native12) WaitD3D12Native();
        }
    };

    bool saved = false;
    if (writeProject) {
        LoadModelFile(app.get(), argv[2], false);
        LoadAccessoryFile(argv[3]);
        if (argc == 6) LoadAccessoryFile(argv[5]);
        app->CameraMode() = 1;
        app->CameraPositionX() = app->CameraPositionZ() = 0;
        app->CameraPositionY() = 8;
        app->CameraDistance() = -52;
        app->CameraPitch() = .4f;
        SetScene(*app, false);
        saved = app->ModelSlot(0) && app->AccessorySlot(0) && (argc == 5 || app->AccessorySlot(1)) &&
            wcscpy_s(app->EnvFileName(), 256, argv[4]) == 0 && SaveSceneFile(app.get());
    } else if (switchBackend) {
        const auto capture = std::filesystem::path(argv[3]);
        const auto originalModel = app->ModelSlot(0);
        const auto originalAccessory = app->AccessorySlot(0);
        saved = originalModel && originalAccessory;
        for (int leg = 0; saved && leg < 3; ++leg) {
            const bool native12 = leg == 1;
            if (plugins::SetDx9ViewportPreference(!native12) != MMS_OK) {
                saved = false;
                break;
            }
            renderFrames(8, native12);
            const auto path = capture.parent_path() /
                (capture.stem().wstring() + L"-" + std::to_wstring(leg) + capture.extension().wstring());
            saved = D3D12NativeEligible(app.get()) == native12 && app->ModelSlot(0) == originalModel &&
                app->AccessorySlot(0) == originalAccessory && Capture(*app, native12, path.c_str());
        }
    } else if (switchBackground) {
        const auto output = std::filesystem::path(argv[3]);
        saved = app->ModelSlot(0) && app->AccessorySlot(0);
        for (int step = 0; saved && step < 3; ++step) {
            app->state.blackBackgroundEnabled = step == 1;
            renderFrames(8, false);
            const auto path = output.parent_path() /
                (output.stem().wstring() + L"-" + std::to_wstring(step) + output.extension().wstring());
            saved = Capture(*app, false, path.c_str());
        }
    } else if (testDevice) {
        const auto output = std::filesystem::path(argv[3]);
        const auto capture = [&](const wchar_t* suffix) {
            const auto file = output.parent_path() / (output.stem().wstring() + suffix + output.extension().wstring());
            return Capture(*app, false, file.c_str());
        };
        const auto renderOne = [&] {
            SetScene(*app, false);
            app->MessageSeen() = 10;
            app->DeltaTime() = 1.f / 30;
            FrameDriver(app.get());
        };
        saved = true;
        if (testReset) {
            renderFrames(8, false);
            saved = capture(L"-before") && PostDeviceReset(app.get());
        } else {
            // Compile the normal stock effect without running a plug-in frame.
            // The fixed renderer leaves it deferred until the scene requests it.
            SetScene(*app, true);
            const auto deadline = GetTickCount64() + 5000;
            while (!DefaultEffectReadyForCapture(app.get()) && GetTickCount64() < deadline) Sleep(1);
            UpdateDefaultEffect(app.get());
            saved = app->Renderer()->effect != nullptr;
        }
        if (saved && (failDepth || failProbe || initFault)) {
            Dx9AllocationFault fault(app->Renderer()->device, failDepth);
            if ((saved = fault.Install())) {
                renderOne();
                saved = fault.failures == 1 && capture(L"-failed");
                std::printf("Allocation fault injected=%u modal dialogs=%u\n", fault.failures, fault.resetDialogs);
            }
        } else if (saved) {
            auto*& effect = app->Renderer()->effect;
            const auto stock = effect;
            if (initNoStock) effect = nullptr;
            renderOne();
            effect = stock;
            saved = (!initNoStock || stock != nullptr) && capture(L"-after");
        }
        if (saved) {
            renderFrames(1, false);
            saved = capture(L"-retry");
        }
    } else if (retryMsaa) {
        auto* assets = app->Renderer()->device;
        const auto output = std::filesystem::path(argv[3]);
        const auto first = output.parent_path() / (output.stem().wstring() + L"-busy" + output.extension().wstring());
        // Leave a caller-owned scene open during the first DX12 frame. The
        // calibration must defer and must not consume the caller's EndScene.
        if (SUCCEEDED(assets->BeginScene())) {
            renderFrames(4, true);
            saved = SUCCEEDED(assets->EndScene()) && Capture(*app, true, first.c_str());
        }
        if (saved) {
            saved = PostDeviceReset(app.get()) && app->Renderer()->device == assets;
            if (saved) {
                renderFrames(4, true);
                saved = Capture(*app, true, argv[3]);
            }
        }
    } else if (captureSequence) {
        const auto output = std::filesystem::path(argv[3]);
        saved = app->ModelSlot(0) && app->AccessorySlot(0);
        for (int frame = 0; frame < 4 && saved; ++frame) {
            renderFrames(1, dx12);
            const auto path = output.parent_path() /
                (output.stem().wstring() + L"-" + std::to_wstring(frame) + output.extension().wstring());
            saved = Capture(*app, dx12, path.c_str());
        }
    } else {
        renderFrames(firstFrame ? 1 : 8, dx12);
        saved = zplot ? CaptureZPlot(*app, argv[3]) : Capture(*app, dx12, argv[3]);
        if (saved && !dx12 && GetEnvironmentVariableW(L"MMS_TEST_DX9_CLEAR", nullptr, 0))
            saved = CaptureOffscreenClear(*app, std::filesystem::path(argv[3]).parent_path() / L"clear.bmp");
    }
    ShutdownCleanup(app.get());
    g_Block = nullptr;
    return saved ? 0 : 5;
}
