#include "mikumikustudio/keyboard_input.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "../../src/render/d3d12_viewport_bones.hpp"
#include "../../src/render/d3d12_viewport_indices.hpp"
#include "../../src/model/model_geometry_cache_load.hpp"
#include "../../src/render/d3d12_viewport_vertices.hpp"
#include "../../src/render/d3d12_viewport_playback.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/viewport_composition.hpp"
#include <mms/legacy_viewport.h>
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
#include <atomic>
#include <dxgi1_4.h>
#include <wrl/client.h>

namespace scheduler_checks {
bool available=true;
bool rejectRender=false;
decltype(&RenderFrameSceneForOutput) realOutputRender=nullptr;
void OutputRender(MMDApp* app) { if(!rejectRender) realOutputRender(app); }
decltype(&IsWindowVisible) realVisible=nullptr;
BOOL WINAPI Visible(HWND window) {
    if(g_Block && (window==g_Block->MainWindow() || window==g_Block->FloatingWindow())) return available;
    return realVisible(window);
}
uint64_t Count(ui_metrics::Counter counter) { return ui_metrics::counts[counter].load(); }
void Tick(MMDApp* app) { Sleep(3); updates::SafePoint(app); }
void Paint(MMDApp* app,const RECT& area) {
    HDC dc=GetDC(app->MainWindow());previewDC=dc;forcedPaintRect=&area;
    SendMessageW(app->MainWindow(),WM_PAINT,0,0);
    previewDC=nullptr;forcedPaintRect=nullptr;ReleaseDC(app->MainWindow(),dc);
}

HWND WINAPI TimelineForeground() { return g_Block->MainWindow(); }

void CheckFrameKeyRepeat(MMDApp* app) {
    const HWND owner = app->MainWindow();
    const HWND previousFocus = GetFocus();
    SetFocus(owner);
    Check(GetFocus() == owner, "the main timeline owns keyboard focus");
    decltype(&GetForegroundWindow) realForeground = nullptr;
    Hook(&GetForegroundWindow, &TimelineForeground, &realForeground);
    unsigned char keys[256]{};
    SetPolledKeyStateForTests(keys);
    Tick(app);

    const int start = app->CurrentFrame();
    keys[VK_RIGHT] = 0x80;
    SetPolledKeyStateForTests(keys);
    Tick(app);
    Check(app->CurrentFrame() == start + 1, "Right press advances one frame immediately");
    const auto deadline = GetTickCount64() + 1200;
    while (app->CurrentFrame() < start + 4 && app->WindowLayoutReady() && GetTickCount64() < deadline)
        Tick(app);
    Check(app->WindowLayoutReady(), "holding Right keeps the coordinator available after the first repeat");
    Check(app->CurrentFrame() >= start + 4, "holding Right advances through multiple repeats without keyboard messages");

    keys[VK_RIGHT] = 0;
    SetPolledKeyStateForTests(keys);
    const int released = app->CurrentFrame();
    for (int i = 0; i < 4; ++i) Tick(app);
    Check(app->CurrentFrame() == released, "releasing Right stops the repeats");
    keys[VK_LEFT] = 0x80;
    SetPolledKeyStateForTests(keys);
    Tick(app);
    Check(app->CurrentFrame() == released - 1, "Left still moves back exactly one frame on press");
    ClearPolledKeyStateForTests();
    Check(MH_DisableHook(&GetForegroundWindow) == MH_OK &&
          MH_RemoveHook(&GetForegroundWindow) == MH_OK, "restore the foreground query");
    SetFocus(previousFocus);
    std::puts("PASS timeline arrow hold and release through the production coordinator");
}

using CompletedFence = UINT64 (WINAPI*)(ID3D12Fence*);
using ArmFence = HRESULT (WINAPI*)(ID3D12Fence*, UINT64, HANDLE);
CompletedFence realCompletedFence = nullptr;
ArmFence realArmFence = nullptr;
bool previewFenceBusy = false;

// Only redirect the idle preview fence on this UI thread. The test WARP
// fence stays at zero until explicitly signalled, independent of GPU speed.
struct PlaybackFenceProbe {
    ID3D12Fence* preview = nullptr;
    ID3D12Fence* delayed = nullptr;
    HANDLE notification = nullptr;
    UINT64 value = 0;
    unsigned attempts = 0, frames = 0;
    bool redraw = false;
};
thread_local PlaybackFenceProbe* playbackProbe = nullptr;

UINT64 WINAPI PreviewFence(ID3D12Fence* fence) {
    if (auto* probe = playbackProbe) {
        if (!probe->preview) probe->preview = fence;
        if (probe->preview == fence && probe->delayed) return realCompletedFence(probe->delayed);
    }
    return previewFenceBusy ? 0 : realCompletedFence(fence);
}
HRESULT WINAPI ArmPreviewFence(ID3D12Fence* fence, UINT64 value, HANDLE event) {
    auto* probe = playbackProbe;
    if (!probe || fence != probe->preview || !probe->delayed || !event)
        return realArmFence(fence, value, event);
    if (++probe->attempts == 1) {
        probe->value = value;
        return E_OUTOFMEMORY;
    }
    // A synchronous drain during teardown can use a later fence value.
    if (value != probe->value) return realArmFence(fence, value, event);
    Check(value != 0, "retry registration for the same submitted frame");
    const HRESULT result = realArmFence(probe->delayed, value, event);
    if (SUCCEEDED(result)) probe->notification = event;
    return result;
}
void CountFenceFrame(MMDApp* app) {
    ++playbackProbe->frames;
    playbackProbe->redraw = app->MessageSeen() != 0;
}

void CheckPlaybackFenceWake(MMDApp* app, ID3D12Fence* delayed) {
    const auto active = app->PlaybackActive();
    const auto seen = app->MessageSeen();
    const auto wake = updates::PlaybackViewportWake(app);
    auto* arm = reinterpret_cast<ArmFence>((*reinterpret_cast<void***>(delayed))[9]);
    Hook(arm, &ArmPreviewFence, &realArmFence);
    Hook(&FrameDriver, &CountFenceFrame);
    PlaybackFenceProbe probe;
    playbackProbe = &probe;
    Check(!DeferBusyD3D12Viewport() && probe.preview, "identify the completed WARP viewport fence");
    probe.delayed = delayed;
    app->PlaybackActive() = 1;
    app->MessageSeen() = 0;

    const auto deadline = GetTickCount64() + 1500;
    while (probe.attempts < 2 && GetTickCount64() < deadline) {
        updates::SafePoint(app);
        if (probe.attempts < 2) updates::WaitForWork(app);
    }
    Check(probe.attempts == 2 && probe.notification && !probe.frames,
          "a failed fence registration retries before sampling playback");
    updates::RequestViewport(app, true);
    constexpr UINT marker = WM_APP + 0x322;
    Check(wake.window && PostMessageW(wake.window, marker, 0, 0), "post input during a playback fence wait");
    updates::WaitForWork(app);
    MSG message{};
    Check(PeekMessageW(&message, wake.window, marker, marker, PM_REMOVE) && message.message == marker,
          "waiting for the fence leaves input for the outer pump");
    // Cross the current watchdog deadline without assuming timer precision.
    Check(WaitForSingleObject(probe.notification, updates::WaitMilliseconds(app)) == WAIT_TIMEOUT,
          "the delayed WARP fence remains pending across a scheduler retry");
    // A stale signal should wake the real message wait without admitting a
    // sample. Retry if preemption let the deadline expire before WaitForWork.
    bool consumed = false;
    const auto until = GetTickCount64() + 1500;
    do {
        // As in WinMain, drain queued input before entering the idle wait.
        for (unsigned i = 0; i < 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        updates::SafePoint(app);
        if (!SetEvent(probe.notification)) break;
        updates::WaitForWork(app);
        consumed = WaitForSingleObject(probe.notification, 0) == WAIT_TIMEOUT;
    } while (!consumed && GetTickCount64() < until);
    updates::SafePoint(app);
    std::printf("METRICS stale-wake=%u registrations=%u frames=%u\n", unsigned(consumed), probe.attempts, probe.frames);
    Check(consumed && probe.attempts == 2 && !probe.frames,
          "a stale signal wakes the pump without resampling, losing the redraw or registering twice");

    Check(SUCCEEDED(delayed->Signal(probe.value)), "release the submitted playback frame");
    updates::WaitForWork(app);
    updates::SafePoint(app);
    Check(probe.frames == 1 && probe.redraw, "fence completion admits one playback evaluation with the pending redraw");
    app->PlaybackActive() = active;
    app->MessageSeen() = seen;
    playbackProbe = nullptr;
    Check(MH_DisableHook(reinterpret_cast<void*>(&FrameDriver)) == MH_OK &&
          MH_RemoveHook(reinterpret_cast<void*>(&FrameDriver)) == MH_OK &&
          MH_DisableHook(arm) == MH_OK && MH_RemoveHook(arm) == MH_OK,
          "restore the playback fence hooks");
}

// WaitD3D12Native signals the live viewport fence once, independently of
// whether the test scene contains any skinned geometry.
struct PreviewSignalProbe final : IUnknown {
    ID3D12CommandQueue* queue = nullptr;
    ID3D12Fence* fence = nullptr;
    unsigned submitted = 0, rejected = 0, recovered = 0;
    bool fail = true;
    std::atomic<ULONG> refs{1};
    HRESULT WINAPI QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown)) return E_NOINTERFACE;
        *out = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG WINAPI AddRef() override { return ++refs; }
    ULONG WINAPI Release() override {
        const auto remaining = --refs;
        if (!remaining) delete this;
        return remaining;
    }
};
thread_local PreviewSignalProbe* signalProbe = nullptr;
using QueueSignal = HRESULT (WINAPI*)(ID3D12CommandQueue*, ID3D12Fence*, UINT64);
using QueueExecute = void (WINAPI*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
QueueSignal realQueueSignal = nullptr;
QueueExecute realQueueExecute = nullptr;
void WINAPI PreviewExecute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    realQueueExecute(queue, count, lists);
    if (signalProbe && queue == signalProbe->queue && count) ++signalProbe->submitted;
}
HRESULT WINAPI PreviewSignal(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value) {
    auto* p = signalProbe;
    if (p && !p->queue) {
        p->queue = queue;
        p->fence = fence;
    }
    const bool match = p && p->submitted && p->queue == queue && p->fence == fence && p->refs > 1;
    if (match && p->fail) {
        ++p->rejected;
        return E_OUTOFMEMORY;
    }
    const auto hr = realQueueSignal(queue, fence, value);
    if (match && SUCCEEDED(hr)) ++p->recovered;
    return hr;
}

void CheckPreviewSignalFailure(MMDApp* app, ID3D12Device* device, const float* world) {
    using Microsoft::WRL::ComPtr;
    D3D12_COMMAND_QUEUE_DESC desc{};
    ComPtr<ID3D12CommandQueue> sample;
    Check(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&sample))), "locate WARP queue methods");
    auto** methods = *reinterpret_cast<void***>(sample.Get());
    Hook(reinterpret_cast<QueueExecute>(methods[10]), &PreviewExecute, &realQueueExecute);
    Hook(reinterpret_cast<QueueSignal>(methods[14]), &PreviewSignal, &realQueueSignal);
    ComPtr<PreviewSignalProbe> probe;
    probe.Attach(new PreviewSignalProbe);
    signalProbe = probe.Get();
    constexpr GUID pin{0x3d410179,0x1405,0x466a,{0x9b,0x7c,0x9c,0x87,0x20,0xb3,0x34,0x3a}};
    Check(WaitD3D12Native() && probe->fence && probe->queue != sample.Get() &&
          SUCCEEDED(probe->fence->SetPrivateDataInterface(pin, probe.Get())) && probe->refs > 1,
          "identify and track the native preview fence");
    Check(!RenderD3D12Native(app, world) && probe->submitted && probe->rejected >= 2 &&
          probe->refs > 1 && !WaitD3D12Native(), "retain the failed preview after submission and drain signals fail");
    const auto previous = probe->rejected;
    EnableD3D12Native(true);
    Check(!RenderD3D12Native(app, world) && probe->rejected > previous && probe->refs > 1,
          "a failed recovery marker prevents replacement of the retained preview");
    probe->fail = false;
    const auto deadline = GetTickCount64() + 3000;
    bool restored = false;
    do {
        EnableD3D12Native(true);
        restored = RenderD3D12Native(app, world);
    } while (!restored && probe->refs > 1 && GetTickCount64() < deadline);
    signalProbe = nullptr;
    Check(MH_DisableHook(methods[10]) == MH_OK && MH_RemoveHook(methods[10]) == MH_OK &&
          MH_DisableHook(methods[14]) == MH_OK && MH_RemoveHook(methods[14]) == MH_OK,
          "restore WARP preview queue methods");
    Check(restored && WaitD3D12Native() && probe->recovered == 1 && probe->refs == 1,
          "a completed recovery marker retires the old fence and restores native preview");
}

void CheckNativePreviewBackpressure(MMDApp* app, const RECT& ui) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> warp;
    ComPtr<ID3D12Device> device;
    if (FAILED(graphics_runtime::CreateFactory2(0, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
        FAILED(graphics_runtime::CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
        std::puts("SKIP native preview backpressure: WARP unavailable");
        return;
    }
    EnableD3D12Cpu(true);
    EnableD3D12Native(true);
    if (!D3D12NativeEligible(app)) {
        EnableD3D12Native(false);
        EnableD3D12Cpu(false);
        std::puts("SKIP native preview backpressure: native viewport route unavailable");
        return;
    }
    ComPtr<ID3D12Fence> fence;
    Check(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))),
          "create a WARP fence to locate the real completion method");
    auto* target = reinterpret_cast<CompletedFence>((*reinterpret_cast<void***>(fence.Get()))[8]);
    Hook(target, &PreviewFence, &realCompletedFence);
    D3DMATRIX world{};
    world._11=world._22=world._33=world._44=1.0f;
    Check(RenderD3D12Native(app, reinterpret_cast<const float*>(&world)) && WaitD3D12Native(),
          "submit an actual native WARP preview before simulating a busy queue");
    CheckPlaybackFenceWake(app, fence.Get());
    const auto before=app->frameRate.presentedFrames;
    previewFenceBusy=true;
    updates::RequestViewport(app);
    Tick(app);
    Check(D3D12ViewportNeedsRetry() && app->frameRate.presentedFrames==before,
          "a busy native fence defers presentation and retains the viewport request");
    app->state.scrollCbSize=0;
    Paint(app,ui);
    Check(app->state.scrollCbSize==sizeof(SCROLLINFO),"editor paints while the native viewport remains busy");
    CheckFrameKeyRepeat(app);
    Check(app->frameRate.presentedFrames==before,"timeline navigation never forces a busy preview to present");
    previewFenceBusy=false;
    Check(MH_DisableHook(target)==MH_OK && MH_RemoveHook(target)==MH_OK,"restore the real GPU fence query");
    const auto deadline=GetTickCount64()+1500;
    while (app->frameRate.presentedFrames==before && GetTickCount64()<deadline) Tick(app);
    Check(app->frameRate.presentedFrames>before,"the retained native preview presents after the fence clears");
    CheckPreviewSignalFailure(app, device.Get(), reinterpret_cast<const float*>(&world));
    EnableD3D12Native(false);
    EnableD3D12Cpu(false);
}

MmsLegacyEditorViewportPresentFnV1 editorPresentMode = nullptr;
unsigned devicePresentCalls = 0;
HRESULT WINAPI ProbeDevicePresent(IDirect3DDevice9* device, const RECT* source, const RECT* destination,
                                   HWND window, const RGNDATA*) {
    ++devicePresentCalls;
    const RECT copy = *source;
    Check(source == destination && !editorPresentMode(device, window, source, &copy),
          "the viewport mode is scoped to the original Present arguments");
    return editorPresentMode(device, window, source, destination) ? D3DERR_WASSTILLDRAWING : D3D_OK;
}

void CheckLegacyViewportDeviceDispatch(MMDApp* app) {
    editorPresentMode = reinterpret_cast<MmsLegacyEditorViewportPresentFnV1>(GetProcAddress(
        GetModuleHandleW(nullptr), MMS_LEGACY_EDITOR_VIEWPORT_PRESENT_V1_EXPORT));
    Check(editorPresentMode != nullptr, "resolve the editor viewport mode through the legacy ABI");
    auto* device = app->Renderer()->device;
    auto& vtable = *reinterpret_cast<void***>(device);
    auto* original = vtable;
    std::array<void*, 119> intercepted{};
    std::memcpy(intercepted.data(), original, sizeof(intercepted));
    intercepted[17] = reinterpret_cast<void*>(&ProbeDevicePresent);
    const RECT viewport{300, 24, 640, 384};
    const HWND window = app->MainWindow();
    vtable = intercepted.data();
    const auto interactive = legacy_mmd_plugin::PresentEditorViewport(device, viewport, window);
    const auto ordinary = legacy_mmd_plugin::Present(device, &viewport, &viewport, window, nullptr);
    vtable = original;
    Check(interactive == D3DERR_WASSTILLDRAWING && ordinary == D3D_OK && devicePresentCalls == 2 &&
          !editorPresentMode(device, window, &viewport, &viewport),
          "preserve an intercepted device Present and scope its busy result to editor presentation");
}

void CheckViewportComposition(MMDApp* app) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> warp;
    ComPtr<ID3D12Device> device;
    if (FAILED(graphics_runtime::CreateFactory2(0, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
        FAILED(graphics_runtime::CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
        std::puts("SKIP composition viewport: WARP unavailable");
        return;
    }
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC commands{};
    commands.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Check(SUCCEEDED(device->CreateCommandQueue(&commands, IID_PPV_ARGS(&queue))),
          "create a direct queue for the composited viewport");
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = desc.Height = 64;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    ComPtr<IDXGISwapChain1> swap;
    Check(SUCCEEDED(factory->CreateSwapChainForComposition(queue.Get(), &desc, nullptr, &swap)),
          "create an actual windowless swap chain");

    const auto publish = reinterpret_cast<MmsLegacyViewportCompositionFnV1>(GetProcAddress(
        GetModuleHandleW(nullptr), MMS_LEGACY_VIEWPORT_COMPOSITION_V1_EXPORT));
    const HWND window = app->MainWindow();
    const RECT viewport{300, 30, 364, 94};
    int owner = 0, other = 0;
    Check(publish && publish(&owner, window, &viewport, swap.Get()) == E_INVALIDARG,
          "a legacy producer can attach only within its editor Present call");
    const RECT outside{-1, 0, 63, 64};
    Check(viewport_composition::Set(&owner, window, &outside, swap.Get()) == E_INVALIDARG,
          "reject composition outside the window client area");
    const auto attached = viewport_composition::Set(&owner, window, &viewport, swap.Get());
    if (attached == E_NOTIMPL) {
        std::puts("SKIP composition viewport: DirectComposition unavailable");
        return;
    }
    Check(attached == S_OK && viewport_composition::Set(&owner, window, &viewport, swap.Get()) == S_OK,
          "attach and reuse the windowless composition target");
    Check(publish(&other, window, nullptr, nullptr) == S_FALSE, "only the current producer can detach the output");
    viewport_composition::HideStale(window, viewport);
    Check(publish(&owner, window, nullptr, nullptr) == S_OK, "fitting editor layout retains the output until retirement");
    Check(viewport_composition::Set(&owner, window, &viewport, swap.Get()) == S_OK,
          "a new output can attach after retirement");
    viewport_composition::HideStale(window, RECT{});
    Check(publish(&owner, window, nullptr, nullptr) == S_FALSE, "collapsed viewport releases its old composition output");
}

using D3D9SwapPresent = HRESULT (WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
D3D9SwapPresent realD3D9Present = nullptr;
unsigned busyD3D9Presents = 0;
bool legacyViewportBusy = false;
HRESULT WINAPI BusyLegacyViewport(IDirect3DSwapChain9* swap, const RECT* source, const RECT* destination,
                                    HWND window, const RGNDATA* dirty, DWORD flags) {
    if (legacyViewportBusy && (flags & D3DPRESENT_DONOTWAIT)) {
        ++busyD3D9Presents;
        return D3DERR_WASSTILLDRAWING;
    }
    return realD3D9Present(swap, source, destination, window, dirty, flags);
}

void CheckLegacyViewportBackpressure(MMDApp* app, const RECT& ui) {
    CheckLegacyViewportDeviceDispatch(app);
    IDirect3DSwapChain9* swap = nullptr;
    Check(SUCCEEDED(app->Renderer()->device->GetSwapChain(0, &swap)) && swap,
          "get the production DX9 viewport swap chain");
    const auto target = reinterpret_cast<D3D9SwapPresent>((*reinterpret_cast<void***>(swap))[3]);
    Hook(target, &BusyLegacyViewport, &realD3D9Present);
    const auto before = app->frameRate.presentedFrames;
    legacyViewportBusy = true;
    updates::RequestViewport(app);
    const auto startDeadline = GetTickCount64() + 1500;
    while (!busyD3D9Presents && GetTickCount64() < startDeadline) Tick(app);
    Check(busyD3D9Presents != 0 && app->frameRate.presentedFrames == before,
          "the interactive DX9 viewport defers a busy presentation without counting a frame");
    app->state.scrollCbSize = 0;
    Paint(app, ui);
    Check(app->state.scrollCbSize == sizeof(SCROLLINFO), "editor paints while DX9 is busy");
    CheckFrameKeyRepeat(app);
    Check(app->frameRate.presentedFrames == before, "timeline key repeat never waits for a busy DX9 present");
    legacyViewportBusy = false;
    Check(MH_DisableHook(reinterpret_cast<void*>(target)) == MH_OK &&
          MH_RemoveHook(reinterpret_cast<void*>(target)) == MH_OK, "restore the DX9 swap chain method");
    swap->Release();
    const auto deadline = GetTickCount64() + 1500;
    while (app->frameRate.presentedFrames == before && GetTickCount64() < deadline) Tick(app);
    Check(app->frameRate.presentedFrames > before, "busy DX9 viewport retries after the driver is ready");
}

void CheckViewportBonePreparation(MMDApp* app) {
    auto a = std::make_unique<mdl::ModelRecord>();
    auto b = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord first[2]{}, second{};
    mdl::ModelMaterialRecord material{};
    for (auto* model : {a.get(), b.get()}) {
        model->loadComplete = 1;
        model->vertexCount = model->materialCount = 1;
        model->materials = &material;
    }
    a->boneCount = 2;
    a->boneTable = first;
    b->boneCount = 1;
    b->boneTable = &second;
    b->physicsMode = 2;
    float world[16]{};
    world[0] = world[5] = world[10] = world[15] = 1.f;
    std::memcpy(first[0].matInit, world, sizeof(world));
    first[0].matInit[0] = 1.5f;
    std::memcpy(second.matInit, world, sizeof(world));
    second.matInit[12] = 3.f;

    GpuModelInput single, reference;
    std::vector<gpu::Bone> packed;
    ViewportBonePreparation preparation(packed);
    const auto append = [&](GpuBoneStream& stream, mdl::ModelRecord* model) {
        auto* raw = reinterpret_cast<unsigned char*>(model);
        const auto base = stream.written;
        Check(PrepareGpuModelInput(app, raw, world, reference, false) &&
              PrepareGpuModelInput(app, raw, world, single, false, &stream) && single.bones.empty() &&
              stream.written == base + reference.bones.size() && packed.size() >= stream.written &&
              !std::memcmp(packed.data() + base, reference.bones.data(), reference.bones.size() * sizeof(gpu::Bone)),
              "stream matches the complete synchronous record for each bone");
    };
    const auto frame = [&](bool enabled, std::size_t reused, const char* message) {
        auto& stream = preparation.Begin(enabled);
        append(stream, a.get());
        append(stream, b.get());
        preparation.Finish();
        Check(packed.size() == 3 && stream.reused == reused, message);
    };
    frame(true, 0, "a fresh all-zero matrix needs full initialization");
    frame(true, 3, "a stationary pose reuses both models immediately");

    {
        struct DraftSource final : display_preview::Source {
            const display_preview::Source* previous = display_preview::source;
            std::shared_ptr<const display_preview::State> pose;
            DraftSource() { display_preview::source = this; }
            ~DraftSource() { display_preview::source = previous; }
            std::shared_ptr<const display_preview::State> Acquire(const MMDApp&) const noexcept override {
                return pose;
            }
        } provider;
        const auto original = packed;
        const auto liveUnchanged = [&] {
            return a->boneTable == first && b->boneTable == &second &&
                !std::memcmp(first[0].matInit, original[0].matrix, sizeof(world)) &&
                !std::memcmp(first[1].matInit, original[1].matrix, sizeof(world)) &&
                !std::memcmp(second.matInit, original[2].matrix, sizeof(world));
        };
        const auto restored = [&] {
            return !display_preview::Active(*a) && liveUnchanged() &&
                !std::memcmp(packed.data(), original.data(), original.size() * sizeof(gpu::Bone));
        };
        auto pose = std::make_shared<display_preview::State>();
        pose->model = a.get();
        pose->visible = 1;
        pose->bones.assign(first, first + 2);
        pose->bones[0].matInit[12] = 17.f;
        provider.pose = std::move(pose);
        const std::weak_ptr<const display_preview::State> lifetime = provider.pose;
        {
            display_preview::Frame preview(*app, true);
            frame(true, 2, "display preview updates one bone and reuses the sibling and other model");
            Check(display_preview::Active(*a) && !display_preview::Active(*b) && liveUnchanged() &&
                  packed[0].matrix[12] == 17.f &&
                  !std::memcmp(&packed[1], &original[1], 2 * sizeof(gpu::Bone)),
                  "preview packs the draft matrix without modifying the registered palette");
            frame(true, 3, "an unchanged display preview reuses its packed pose");
            {
                display_preview::Frame output(*app, false);
                frame(true, 2, "nested output replaces only the previewed bone");
                Check(restored(), "nested output sees the exact original records");
            }
            provider.pose.reset();
            frame(true, 2, "the outer frame retains its pose after the gesture is cancelled");
            Check(!lifetime.expired() && packed[0].matrix[12] == 17.f && liveUnchanged(),
                  "a cancelled draft stays alive only for its in-flight draw");
        }
        Check(lifetime.expired(), "the completed preview releases its private palette");
        frame(true, 2, "the next frame restores only the previously previewed bone");
        Check(restored(), "closing a display preview restores all GPU records byte for byte");
        frame(true, 3, "the restored pose is immediately reusable");
    }

    for (int i = 0; i < 4; ++i) {
        first[0].matInit[12] += 1.f;
        frame(true, 2, "moving one bone preserves the static sibling and second model");
    }
    frame(true, 3, "stopping playback reuses the last animated pose");
    auto& resume = preparation.Begin(true);
    append(resume, a.get());
    second.matInit[0] = 2.f;
    append(resume, b.get());
    preparation.Finish();
    Check(resume.reused == 2, "resumed playback sees late changes before the second model is packed");

    auto& partial = preparation.Begin(true);
    append(partial, a.get());
    frame(true, 0, "interrupted gathering cannot publish partial results");
    auto& shortened = preparation.Begin(true);
    append(shortened, a.get());
    preparation.Finish();
    Check(packed.size() == 2 && shortened.reused == 2, "detach a model and truncate the stream");
    auto& transform = packed.emplace_back();
    std::memcpy(transform.matrix, second.matInit, sizeof(transform.matrix));
    frame(true, 2, "a matching accessory matrix is not a completed model bone");
    frame(false, 0, "offline and legacy paths bypass cached records");
    frame(true, 0, "uncached frames cannot seed the next pose");

    auto& hooked = preparation.Begin(true);
    hooked.CheckSource(false, hooked.control);
    append(hooked, a.get());
    append(hooked, b.get());
    preparation.Finish();
    Check(!hooked.reused && !hooked.cacheable, "a substituted routine disallows reuse and publication");
    frame(true, 0, "restoring the native routine rebuilds all records once");
    const auto control = _mm_getcsr();
    _mm_setcsr(control ^ _MM_ROUND_DOWN);
    frame(true, 0, "changing floating-point control invalidates the previous pose");
    _mm_setcsr(control);
    frame(true, 0, "restoring floating-point control invalidates the alternate pose");
    frame(true, 3, "unchanged native controls and matrices reuse all records");

    auto& reordered = preparation.Begin(true);
    append(reordered, b.get());
    append(reordered, a.get());
    preparation.Finish();
    Check(reordered.reused == 0, "model reorder compares the actual source at each packed offset");
    preparation.Begin(true);
    preparation.Finish();
    Check(packed.empty(), "clearing all models also clears the valid prefix");
    frame(true, 0, "a reloaded scene starts with no reusable records");

    std::atomic<bool> indexWake{false};
    ViewportPreparationWorker worker;
    worker.SetCompletion([&] { indexWake = true; });
    ViewportIndexPreparation indices(worker);
    const std::uint32_t triangle[]{0, 1, 2};
    const std::vector<ViewportModelIndices> sources{{1, 3, 3, true, triangle}};
    const ViewportIndexPreparation::Topology* mesh = nullptr;
    Check(!indices.Poll(sources, mesh), "queue required indices after packing a pose");
    const auto until = GetTickCount64() + 1500;
    while (!indexWake && GetTickCount64() < until) Sleep(1);
    Check(indexWake && indices.Poll(sources, mesh) && mesh, "required indices wake the viewport when ready");
    std::puts("PASS viewport bone packing reuses exact records without worker jobs or deferred frames");
}

void CheckViewportIndexPreparation() {
    ViewportPreparationWorker worker;
    ViewportIndexPreparation preparation(worker);
    std::vector<std::uint16_t> pmd{2, 900, 0, 900, 1, 900};
    std::vector<std::uint32_t> pmx{1, 2, 0};
    constexpr unsigned pmdSlot = 11, pmxSlot = 5;
    std::vector<ViewportModelIndices> ordered{
        {pmdSlot, 3, 3, false, pmd.data()}, {pmxSlot, 3, 3, true, pmx.data()}
    };
    const ViewportIndexPreparation::Topology* mesh = nullptr;
    Check(!preparation.Poll(ordered, mesh) && !mesh, "queue preview model indices without waiting");
    const auto waitForMesh = [&] {
        const auto deadline = GetTickCount64() + 1500;
        while (!preparation.Poll(ordered, mesh) && GetTickCount64() < deadline) Sleep(1);
        Check(mesh != nullptr, "publish prepared preview model indices");
    };
    std::swap(ordered[0], ordered[1]);
    pmx[1] = 0;
    waitForMesh();
    Check(mesh->first[pmxSlot] == 0 && mesh->first[pmdSlot] == 3 &&
          mesh->indices == std::vector<unsigned>{1, 0, 0, 5, 3, 4},
          "reject stale topology and rebase PMD and PMX in the current draw order");
    const auto* cached = mesh;
    Check(preparation.Poll(ordered, mesh) && mesh == cached, "reuse unchanged preview mesh topology");
    pmd[0] = 3;
    bool rejected = false;
    try { waitForMesh(); }
    catch (const std::runtime_error&) { rejected = true; }
    Check(rejected, "reject out-of-range model indices before recording DX12 commands");
}

void CheckViewportIndexWrites() {
    constexpr unsigned count = 49152;
    constexpr auto bytes = count * sizeof(std::int32_t);
    using Indices = std::unique_ptr<std::int32_t, model_geometry_cache::IndexDelete>;
    const auto allocate = [] {
        return Indices(static_cast<std::int32_t*>(model_indices::Allocate(bytes)));
    };
    auto storage = allocate();
    auto* data = storage.get();
    std::fill_n(data, count, 0);
    const auto initial = model_indices::Observe(data, bytes);
    const bool watched = initial != 0;
    std::printf("METRICS model index watch=%d bytes=%zu\n", int(watched), bytes);
    ViewportPreparationWorker worker;
    ViewportIndexPreparation first(worker), second(worker);
    std::vector<ViewportModelIndices> source{{1, 100000, count, true, data}};
    const ViewportIndexPreparation::Topology* result = nullptr;
    std::uint64_t skipped = 0;
    const auto wait = [&](ViewportIndexPreparation& owner) {
        const auto deadline = GetTickCount64() + 1500;
        while (!owner.Poll(source, result, &skipped) && GetTickCount64() < deadline) Sleep(1);
        Check(result && result->indices.size() == source[0].count, "publish current index extent");
    };
    Check(!first.Poll(source, result, &skipped), "capture the initial index stream");
    data[count - 1] = 65538;
    wait(first);
    Check(result->indices.back() == 65538, "pending PMX capture observes same-address high-word writes");
    wait(second);
    Check(first.Poll(source, result, &skipped) && skipped == (watched ? bytes : 0),
          "only a registered clean allocation skips its exact comparison");
    const auto unchanged = result->revision;
    *static_cast<volatile std::int32_t*>(data) = 0;
    Check(first.Poll(source, result, &skipped) && !skipped && result->revision == unchanged,
          "same-value writes compare bytes and retain topology identity");
    Check(first.Poll(source, result, &skipped) && skipped == (watched ? bytes : 0),
          "the next clean poll can reuse the verified observation");
    data[0] = 4;
    data[count / 2] = 5;
    data[count - 1] = 6;
    for (auto* owner : {&first, &second}) {
        Check(!owner->Poll(source, result, &skipped) && !result,
              "consuming write flags cannot hide edits from another topology");
        wait(*owner);
        Check(result->indices.front() == 4 && result->indices[count / 2] == 5 && result->indices.back() == 6,
              "all dirty pages are represented in the replacement topology");
    }
    source[0].count = 3;
    wait(first);
    data[count - 1] = 7;
    Check(first.Poll(source, result, &skipped) && skipped == 0,
          "a shorter consumer sees writes outside its own range");
    source[0].count = count;
    wait(second);
    Check(result->indices.back() == 7, "restore the longer range without a stale tail");
    if (watched) {
        source[0].count = count + 1;
        bool rejected = false;
        try { first.Poll(source, result); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "reject an oversized registered range before copying it");
        source[0].count = count;
    }

    source[0].pmx = false;
    wait(first);
    data[0] = 0x12340009;
    wait(first);
    Check(result->indices.front() == 9, "PMD consumes the low half of each four-byte record");
    const auto pmdRevision = result->revision;
    data[0] = 0x43210009;
    wait(first);
    Check(result->indices.front() == 9 && result->revision != pmdRevision,
          "PMD still checks the complete record including its legacy half");

    std::vector<std::int32_t> external(data, data + count);
    source[0].source = external.data();
    Check(first.Poll(source, result, &skipped) && !skipped,
          "an external replacement never inherits a watched identity");
    external.back() = 19;
    wait(first);
    Check(!skipped && result->indices.back() == 19, "detect external in-place writes");
    source[0].source = data;
    wait(first);
    Check(result->indices.back() == 7, "restore the host array after a temporary replacement");

    const auto old = model_indices::Observe(data, bytes);
    storage.reset();
    storage = allocate();
    data = storage.get();
    std::fill_n(data, count, 1);
    const auto current = model_indices::Observe(data, bytes);
    Check(!old || !current || old != current, "a new allocation never reuses a live observation");
    source[0].source = data;
    wait(first);
    Check(result->indices.front() == 1 && result->indices.back() == 1,
          "a replacement allocation cannot reuse old topology bytes");
}

void CheckViewportVertexPreparation(MMDApp* app) {
    std::atomic<bool> vertexWake{false};
    ViewportPreparationWorker worker;
    ViewportVertexPreparation preparation(worker);
    auto pmd = std::make_unique<mdl::ModelRecord>();
    auto pmx = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{};
    bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1.f;
    mdl::ModelMaterialRecord material{};
    for (auto* model : {pmd.get(), pmx.get()}) {
        model->loadComplete = 1;
        model->vertexCount = model->boneCount = model->materialCount = 1;
        model->boneTable = &bone;
        model->materials = &material;
    }
    mdl::PmdVertex pmdVertex{};
    pmdVertex.weightPercent = 65;
    pmd->rawVertices = &pmdVertex;
    mdl::PmxVertex pmxVertex{};
    pmx->physicsMode = 2;
    pmx->pmxAdditionalUvCount = 1;
    pmx->pmxVertices = &pmxVertex;

    mdl::PmdVertexMorphEntry base{0, {1.f, 2.f, 3.f}};
    mdl::PmdVertexMorphEntry offset{0, {2.f, -1.f, .25f}};
    pmd->morph0Table = pmx->morph0Table = &base;
    pmd->morph0Count = pmx->morph0Count = 1;
    mdl::MorphRecord pmdMorphs[2]{}, pmxMorphs[4]{};
    pmd->morphs = pmdMorphs;
    pmd->morphCount = 2;
    pmdMorphs[0].value = 1;
    pmdMorphs[1].value = .75f;
    pmdMorphs[1].offsetCount = 1;
    pmdMorphs[1].vertexEntries = &offset;
    pmx->morphs = pmxMorphs;
    pmx->morphCount = 4;
    mdl::PmxGroupMorphEntry group{1, .25f}, flip{2, .65f};
    mdl::PmxUvMorphEntry uvBase{0, {.2f, .3f, .4f, .5f}}, uvOffset{0, {1, 2, 3, 4}};
    pmx->uvMorphTables.byFamily[1] = &uvBase;
    pmx->uvMorphCounts.byFamily[1] = 1;
    pmxMorphs[0].value = .6f;
    pmxMorphs[0].groupCount = 1;
    pmxMorphs[0].groupEntries = &group;
    pmxMorphs[1] = pmdMorphs[1];
    pmxMorphs[1].type = 1;
    pmxMorphs[2].type = 4;
    pmxMorphs[2].uvCounts[1] = 1;
    pmxMorphs[2].uvEntries[1] = &uvOffset;
    pmxMorphs[3].type = 9;
    pmxMorphs[3].value = 1;
    pmxMorphs[3].groupCount = 1;
    pmxMorphs[3].groupEntries = &flip;

    const unsigned pmdSlot = kModelSlotCount - 1, pmxSlot = kModelSlotCount - 2;
    auto* savedPmd = app->ModelSlot(pmdSlot);
    auto* savedPmx = app->ModelSlot(pmxSlot);
    auto* pmdBytes = reinterpret_cast<unsigned char*>(pmd.get());
    auto* pmxBytes = reinterpret_cast<unsigned char*>(pmx.get());
    app->ModelSlot(pmdSlot) = pmdBytes;
    app->ModelSlot(pmxSlot) = pmxBytes;
    const std::vector<ViewportModelIndices> models{ModelIndices(pmdSlot, *pmd), ModelIndices(pmxSlot, *pmx)};
    const std::vector<std::uint64_t> stamp{1};
    float world[16]{};
    world[0] = world[5] = world[10] = world[15] = 1.f;
    GpuModelInput syncPmd, syncPmx;
    Check(PrepareGpuModelInput(app, pmdBytes, world, syncPmd) &&
          PrepareGpuModelInput(app, pmxBytes, world, syncPmx), "prepare reference PMD and PMX vertices");
    const auto expectedPmd = pmdVertex;
    const auto expectedPmx = pmxVertex;
    Check(expectedPmd.position[0] == 2.5f && std::abs(expectedPmx.position[0] - 2.8f) < 1e-6f &&
          std::abs(expectedPmx.additionalUvByComponent[0][0] - .85f) < 1e-6f,
          "the reference applies PMD positions and PMX group, flip and UV morphs");

    pmdVertex.position[0] = pmxVertex.position[0] = 0;
    pmxMorphs[1].value = .125f;
    bool prepared = false;
    const auto pollPlayback = [&] {
        return preparation.Poll(*app, models, stamp, prepared, /*editing=*/false, /*deferAllowed=*/true);
    };
    Check(!pollPlayback() && !prepared,
          "queue copied model vertices and morphs without waiting");
    pmxMorphs[1].value = .75f;
    const auto deadline = GetTickCount64() + 1500;
    while (!pollPlayback() && GetTickCount64() < deadline) Sleep(1);
    Check(prepared && pmxVertex.position[0] == 0, "reject stale weights and keep live vertices untouched before publication");
    std::vector<gpu::Vertex> packed;
    preparation.Publish(*app, packed);
    RebaseGpuVertex(syncPmd.vertices.front(), 1, 0, 0);
    RebaseGpuVertex(syncPmx.vertices.front(), 1, 1, 1);
    Check(packed.size() == 2 &&
          std::memcmp(&packed[0], &syncPmd.vertices.front(), sizeof(gpu::Vertex)) == 0 &&
          std::memcmp(&packed[1], &syncPmx.vertices.front(), sizeof(gpu::Vertex)) == 0 &&
          std::memcmp(pmdVertex.position, expectedPmd.position, sizeof(pmdVertex.position)) == 0 &&
          std::memcmp(pmxVertex.position, expectedPmx.position, sizeof(pmxVertex.position)) == 0 &&
          std::memcmp(pmxVertex.additionalUvByComponent, expectedPmx.additionalUvByComponent,
                      sizeof(pmxVertex.additionalUvByComponent)) == 0,
          "publish vertex records and native morph data identical to the synchronous path");

    worker.SetCompletion([&] { vertexWake = true; });
    Check(!pollPlayback(), "queue a new vertex snapshot");
    app->ModelSlot(pmdSlot) = savedPmd;
    app->ModelSlot(pmxSlot) = savedPmx;
    pmd.reset();
    pmx.reset();
    const auto until = GetTickCount64() + 1500;
    while (!vertexWake && GetTickCount64() < until) Sleep(1);
    Check(vertexWake, "required vertex preparation wakes the viewport after model removal");
}

unsigned playbackRetryCalls = 0;
DWORD presentDelayMs = 0;
bool PretendPlaybackSampleHeld(MMDApp*) { return true; }
void CountPlaybackRetry(MMDApp* app) {
    ++playbackRetryCalls;
    if (presentDelayMs) {
        Sleep(presentDelayMs);
        ++app->frameRate.presentedFrames;
    }
}

void CheckEarlyPlaybackWake(MMDApp* app) {
    Hook(&D3D12PlaybackSampleHeld, &PretendPlaybackSampleHeld);
    Hook(&FrameDriver, &CountPlaybackRetry);
    const float cap = app->FpsLimit();
    const bool follow = app->PlaybackTiming().displayFollowsPlaybackFps;
    const auto messageSeen = app->MessageSeen();
    app->PlaybackTiming().displayFollowsPlaybackFps = false;
    app->FpsLimit() = 8;
    const auto wake = updates::PlaybackViewportWake(app);
    Check(wake.window != nullptr, "capture the live scheduler notification target");

    DWORD next = 0;
    for (unsigned attempt = 0; attempt < 4 && (next < 25 || next >= 100); ++attempt) {
        const auto calls = playbackRetryCalls;
        const auto deadline = GetTickCount64() + 500;
        updates::RequestViewport(app);
        while (playbackRetryCalls == calls && GetTickCount64() < deadline) Tick(app);
        Check(playbackRetryCalls == calls + 1, "establish the regular playback evaluation deadline");
        Sleep(55);
        next = updates::WaitMilliseconds(app);
    }
    Check(next >= 25 && next < 100, "sample the deadline before the normal playback tick");
    const auto active = app->PlaybackActive();
    app->PlaybackActive() = 1;
    const auto calls = playbackRetryCalls;
    std::thread worker([wake] { wake.Post(); });
    worker.join();
    updates::WaitForWork(app);
    MSG packet{};
    while (PeekMessageW(&packet, wake.window, 0, 0, PM_REMOVE)) DispatchMessageW(&packet);
    updates::SafePoint(app);
    Check(playbackRetryCalls == calls + 1 && updates::WaitMilliseconds(app) <= next,
          "a completed viewport sample runs early without moving the regular deadline");

    // Finish another held sample after the pending regular deadline.
    // The hook models a slow Present without sending input to a real window.
    const auto before = app->frameRate.presentedFrames;
    const auto remaining = updates::WaitMilliseconds(app);
    Check(remaining > 0 && remaining < 100, "regular deadline still pending before the second wake");
    presentDelayMs = remaining + 5;
    wake.Post();
    while (PeekMessageW(&packet, wake.window, 0, 0, PM_REMOVE)) DispatchMessageW(&packet);
    updates::SafePoint(app);
    presentDelayMs = 0;
    Check(playbackRetryCalls == calls + 2 && updates::WaitMilliseconds(app) == 0,
          "crossing the deadline during an early presentation makes the next tick immediately eligible");
    updates::SafePoint(app);
    Check(playbackRetryCalls == calls + 3 && updates::WaitMilliseconds(app) > 0,
          "one regular tick follows the late presentation without a catch-up burst");

    // Exercise a notification dispatched when the regular tick is already
    // due. Intermediate preparation must not leave the pump spinning.
    const auto dueWake = [&](bool present) {
        const auto timeout = GetTickCount64() + 600;
        while (updates::WaitMilliseconds(app) && GetTickCount64() < timeout) Sleep(2);
        Check(!updates::WaitMilliseconds(app), "reach the next playback deadline");
        presentDelayMs = present ? 1 : 0;
        wake.Post();
        while (PeekMessageW(&packet, wake.window, 0, 0, PM_REMOVE)) DispatchMessageW(&packet);
        updates::SafePoint(app);
        presentDelayMs = 0;
    };
    dueWake(false);
    Check(playbackRetryCalls == calls + 4 && updates::WaitMilliseconds(app) > 0,
          "partial preparation at the deadline waits for another wake or tick");
    dueWake(true);
    Check(playbackRetryCalls == calls + 5 && updates::WaitMilliseconds(app) == 0,
          "a held sample presented on a late wake still leaves evaluation due");

    app->FpsLimit() = 100;
    const auto deadline = GetTickCount64() + 600;
    presentDelayMs = 25;
    while (app->frameRate.presentedFrames == before + 2 && GetTickCount64() < deadline) Tick(app);
    presentDelayMs = 0;
    Check(app->frameRate.presentedFrames == before + 3 && updates::WaitMilliseconds(app) == 0,
          "a completed 25 ms frame at 100 FPS is eligible again at the next pump");
    app->frameRate.presentedFrames = before;
    app->PlaybackActive() = active;

    app->PlaybackTiming().displayFollowsPlaybackFps = follow;
    app->FpsLimit() = cap;
    app->MessageSeen() = messageSeen;
    Check(MH_DisableHook(reinterpret_cast<void*>(&FrameDriver)) == MH_OK &&
          MH_RemoveHook(reinterpret_cast<void*>(&FrameDriver)) == MH_OK &&
          MH_DisableHook(reinterpret_cast<void*>(&D3D12PlaybackSampleHeld)) == MH_OK &&
          MH_RemoveHook(reinterpret_cast<void*>(&D3D12PlaybackSampleHeld)) == MH_OK,
          "restore the playback scheduler hooks");
}

void CheckViewportPlaybackSample(MMDApp* app) {
    const auto oldStep = app->PlaybackPhysicsClock().step;
    const auto oldActive = app->PlaybackActive();
    const auto oldCursor = app->PlaybackCursorSeconds();
    const auto oldFrame = app->CurrentFrame();
    const auto oldAnchor = app->PlaybackClockAnchorLow();
    app->PlaybackActive() = 1;
    const auto sample = ViewportPlaybackSample::Capture(*app);
    Check(sample.Matches(app), "retain the sampled playback time while viewport preparation runs");

    app->CurrentFrame()++;
    Check(!sample.Matches(app), "a timeline seek invalidates the held playback sample");
    app->CurrentFrame() = oldFrame;
    app->PlaybackCursorSeconds() += .125;
    Check(!sample.Matches(app), "a fractional timeline seek also invalidates the held sample");
    app->PlaybackCursorSeconds() = oldCursor;
    app->PlaybackClockAnchorLow()++;
    Check(!sample.Matches(app), "a new playback clock invalidates an outstanding sample");
    app->PlaybackClockAnchorLow() = oldAnchor;
    app->PlaybackPhysicsClock().step++;
    Check(!sample.Matches(app), "a new physics step invalidates an outstanding sample");
    app->PlaybackPhysicsClock().step = oldStep;
    app->PlaybackActive() = 0;
    Check(!sample.Matches(app), "stopping playback releases the held sample");
    app->PlaybackActive() = oldActive;
}

// Keep the real device, swap chain, failures and busy responses. A hidden
// window can only model visibility changes, never verify actual scanout.
decltype(&legacy_mmd_plugin::PresentEditorViewport) realEditorPresent = nullptr;
enum class ExposureResult { Actual, Covered, Recovered };
ExposureResult exposureResult = ExposureResult::Actual;
unsigned coveredPresents = 0, simulatedRecoveries = 0;
HRESULT HiddenEditorPresent(IDirect3DDevice9* device, const RECT& area, HWND window, MMDApp* app) noexcept {
    const auto hr = realEditorPresent(device, area, window, app);
    if (exposureResult == ExposureResult::Actual || !app || app != g_Block ||
        window != app->MainWindow() || realVisible(window) ||
        (hr != D3D_OK && hr != S_PRESENT_OCCLUDED)) return hr;
    if (exposureResult == ExposureResult::Covered) {
        if (!updates::RepaintOnly()) return hr;
        ++coveredPresents;
        return S_PRESENT_OCCLUDED;
    }
    if (hr == S_PRESENT_OCCLUDED) ++simulatedRecoveries;
    return D3D_OK;
}

decltype(&SetTimer) realCoordinatorTimer = nullptr;
HWND failFirstTimer = nullptr;
UINT_PTR WINAPI FailFirstCoordinatorTimer(HWND window, UINT_PTR id, UINT delay, TIMERPROC callback) {
    if (failFirstTimer && window == failFirstTimer && id == 1) {
        failFirstTimer = nullptr;
        return 0;
    }
    return realCoordinatorTimer(window, id, delay, callback);
}

void DispatchModalTimer(HWND wake) {
    MSG msg{};
    const auto timeout = GetTickCount64() + 1000;
    while (!PeekMessageW(&msg, wake, WM_TIMER, WM_TIMER, PM_REMOVE) && GetTickCount64() < timeout)
        Sleep(2);
    Check(msg.message == WM_TIMER && msg.hwnd == wake && msg.wParam == 1,
          "the native modal loop receives a real coordinator timer");
    DispatchMessageW(&msg);
}

void CheckMovePlayback(MMDApp* app) {
    const auto window = app->MainWindow();
    const auto wake = updates::PlaybackViewportWake(app).window;
    const auto blocked = [&] {
        const auto before = Count(ui_metrics::FrameDriver);
        updates::RequestViewport(app);
        updates::SafePoint(app);
        Check(Count(ui_metrics::FrameDriver) == before && updates::WaitMilliseconds(app) == 100,
              "an edit or unrelated dispatch cannot pump a frame");
    };
    constexpr UINT deadline = WM_APP + 0x75;
    const auto timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_MODIFY_STATE | SYNCHRONIZE);
    const bool precise = timer != nullptr;
    if (timer) CloseHandle(timer);
    MSG stale{};
    // Model the two scopes retained by DefWindowProc without synthesizing input.
    // The notifications and timer messages go through the real window procedures.
    const auto move = [&](WPARAM hit, WPARAM command) {
        MSG pending{};
        while (PeekMessageW(&pending, wake, deadline, deadline, PM_REMOVE)) DispatchMessageW(&pending);
        updates::MessageScope press(window, WM_NCLBUTTONDOWN, hit);
        {
            updates::MessageScope system(window, WM_SYSCOMMAND, command);
            blocked();
            SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
            Check(updates::SystemLoopOwnsInput(), "the move loop owns its gesture");
            const auto before = Count(ui_metrics::FrameDriver);
            const auto cursor = app->PlaybackCursorSeconds();
            {
                updates::MessageScope edit(window, WM_COMMAND, 0);
                blocked();
            }
            updates::RequestViewport(app);
            if (precise) {
                if (stale.hwnd) {
                    DispatchMessageW(&stale);
                    Check(Count(ui_metrics::FrameDriver) == before, "previous move cannot wake a new gesture");
                }
                // Service only private deadline messages. The first primes the
                // wait at depth two and the next requires a timer callback.
                for (int i = 0; i < 2; ++i) {
                    MSG msg{};
                    const auto timeout = GetTickCount64() + 1000;
                    while (!PeekMessageW(&msg, wake, deadline, deadline, PM_REMOVE) && GetTickCount64() < timeout)
                        Sleep(1);
                    Check(msg.hwnd == wake && msg.message == deadline, "receive precise move deadline");
                    DispatchMessageW(&msg);
                    stale = msg;
                }
                Check(Count(ui_metrics::FrameDriver) > before && app->PlaybackCursorSeconds() > cursor,
                      "private deadlines advance live playback independently of WM_TIMER");
            }
            const auto priorTimer = Count(ui_metrics::FrameDriver);
            for (int i = 0; i < 3; ++i) DispatchModalTimer(wake);
            Check(Count(ui_metrics::FrameDriver) > priorTimer, "WM_TIMER alone still advances move playback");
            Check(Count(ui_metrics::FrameDriver) > before && app->PlaybackCursorSeconds() > cursor,
                  "timers advance playback during non-client tracking without a geometry change");
            SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
            Check(!updates::SystemLoopOwnsInput() && !KillTimer(wake, 1),
                  "move exit releases the gesture and coordinator timer");
            blocked();
        }
        updates::MessageScope sibling;
        SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
        blocked();
        SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    };
    move(HTCAPTION, SC_MOVE | HTCAPTION);
    move(HTRIGHT, SC_SIZE | WMSZ_RIGHT);
    const auto reject = [&](UINT outer, HWND child, WPARAM command) {
        updates::MessageScope parent(window, outer, 0);
        updates::MessageScope nested(child, WM_SYSCOMMAND, command);
        SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
        blocked();
        SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    };
    reject(WM_COMMAND, window, SC_MOVE);
    reject(WM_NCLBUTTONDOWN, wake, SC_MOVE);
    reject(WM_NCLBUTTONDOWN, window, SC_RESTORE);
    const auto before = Count(ui_metrics::FrameDriver);
    Tick(app);
    Check(Count(ui_metrics::FrameDriver) > before, "outer pump resumes after move and rejects");
}

void CheckModalWakeTimer(MMDApp* app) {
    const auto wake = updates::PlaybackViewportWake(app).window;
    Check(wake && !KillTimer(wake, 1), "outer playback pump has no duplicate window timer");
    updates::ObserveMessage(app, WM_ENTERMENULOOP, 0, 0);
    updates::ObserveMessage(app, WM_ENTERMENULOOP, 0, 0);
    DispatchModalTimer(wake);
    updates::ObserveMessage(app, WM_EXITMENULOOP, 0, 0);
    DispatchModalTimer(wake);
    updates::ObserveMessage(app, WM_EXITMENULOOP, 0, 0);
    Check(!KillTimer(wake, 1), "exit from the last nested menu retires its timer");
    MSG packet{};
    while (PeekMessageW(&packet, wake, 0, 0, PM_REMOVE)) DispatchMessageW(&packet);
    Hook(&SetTimer, &FailFirstCoordinatorTimer, &realCoordinatorTimer);
    failFirstTimer = wake;
    updates::ObserveMessage(app, WM_ENTERSIZEMOVE, 0, 0);
    Check(!failFirstTimer && PeekMessageW(&packet, wake, WM_APP, 0xbfff, PM_REMOVE),
          "a failed first timer posts a modal retry");
    DispatchMessageW(&packet);
    Check(MH_DisableHook(reinterpret_cast<void*>(&SetTimer)) == MH_OK &&
          MH_RemoveHook(reinterpret_cast<void*>(&SetTimer)) == MH_OK, "restore timer allocation");
    DispatchModalTimer(wake);
    updates::ObserveMessage(app, WM_EXITSIZEMOVE, 0, 0);
    Check(!KillTimer(wake, 1), "leaving move or size returns timing to the outer pump");
}

void CheckCoveredRepaint(MMDApp* app) {
    const auto before = app->frameRate.presentedFrames;
    const auto scenes = Count(ui_metrics::Scene);
    exposureResult = ExposureResult::Covered;
    updates::RequestViewport(app);
    Tick(app);
    Check(coveredPresents == 1 && app->frameRate.presentedFrames == before,
          "a covered repaint consumes a backbuffer without counting a visible frame");
    for (unsigned i = 0; i < 4; ++i) Tick(app);
    Check(coveredPresents == 1 && Count(ui_metrics::Scene) == scenes + 1,
          "idle evaluations do not rebuild the covered viewport every tick");
    updates::RequestViewport(app, true);
    Tick(app);
    Check(coveredPresents == 2 && app->frameRate.presentedFrames == before,
          "fresh geometry can repaint immediately during occlusion");
    exposureResult = ExposureResult::Recovered;
    const auto deadline = GetTickCount64() + 1500;
    while (app->frameRate.presentedFrames == before && GetTickCount64() < deadline) Tick(app);
    Check(app->frameRate.presentedFrames == before + 1 && Count(ui_metrics::Scene) == scenes + 3,
          "one delayed idle repaint recovers without a new damage notification");
    exposureResult = ExposureResult::Actual;
    Sleep(110);
    Tick(app);
    Check(Count(ui_metrics::Scene) == scenes + 3, "successful recovery cancels the occlusion retry");
}

void Run(MMDApp* app) {
    CheckViewportPlaybackSample(app);
    CheckViewportVertexPreparation(app);
    CheckViewportIndexPreparation();
    CheckViewportIndexWrites();
    CheckViewportBonePreparation(app);
    Hook(&IsWindowVisible,&Visible,&realVisible);
    Hook(&RenderFrameSceneForOutput,&OutputRender,&realOutputRender);
    app->FpsLimit()=1000;app->FrameVolumeControlEnabled()=1;
    // Establish the clean baseline with a completed startup repaint. A
    // pending occlusion retry would otherwise look like later UI damage.
    Hook(&legacy_mmd_plugin::PresentEditorViewport, &HiddenEditorPresent, &realEditorPresent);
    exposureResult = ExposureResult::Recovered;
    Check(updates::Initialize(app),"initialize production update coordinator");
    // Drain startup notifications and the existing two-pass pose gate.
    for(unsigned n=0;n<20;++n) {
        MSG msg{};for(unsigned i=0;i<64 && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i) {TranslateMessage(&msg);DispatchMessageW(&msg);}
        Tick(app);
    }
    Check(app->MessageSeen()==0,"stopped scene reaches a clean render gate");
    // MessageSeen can be clear while a busy startup Present is queued for
    // retry. Require two real idle evaluations before attributing any new
    // scene work to the UI messages below.
    unsigned quiet = 0;
    const auto idleDeadline = GetTickCount64() + 1500;
    while (quiet < 2 && GetTickCount64() < idleDeadline) {
        const auto priorTick = Count(ui_metrics::FrameDriver);
        const auto priorScene = Count(ui_metrics::Scene);
        Tick(app);
        if (Count(ui_metrics::FrameDriver) == priorTick) continue;
        quiet = !app->MessageSeen() && Count(ui_metrics::Scene) == priorScene ? quiet + 1 : 0;
    }
    Check(quiet == 2, "startup has two consecutive idle evaluations before UI damage");
    exposureResult = ExposureResult::Actual;
    auto* world=app->Physics()->world;
    Check(world!=nullptr,"production physics world exists");
    btSphereShape shape(.1f);btVector3 inertia;shape.calculateLocalInertia(1,inertia);
    btRigidBody::btRigidBodyConstructionInfo bodyInfo(1,nullptr,&shape,inertia);
    btRigidBody body(bodyInfo);auto transform=btTransform::getIdentity();transform.setOrigin(btVector3(0,100,0));
    body.setWorldTransform(transform);body.setLinearVelocity(btVector3(1,0,0));world->addRigidBody(&body);
    const auto scene=Count(ui_metrics::Scene), effect=Count(ui_metrics::EffectBegin), present=Count(ui_metrics::Present), reset=Count(ui_metrics::Reset);
    const RECT ui{0,50,app->SidebarWidth()-10,90};
    for(unsigned i=0;i<8;++i) Paint(app,ui);
    for(unsigned i=0;i<8;++i)
        SendMessageW(app->MainWindow(),WM_MOUSEMOVE,0,MAKELPARAM(10+i,80));
    const auto scroll=GetDlgItem(app->MainWindow(),panel::kTimelineVScroll);
    SendMessageW(app->MainWindow(),WM_VSCROLL,SB_LINEDOWN,reinterpret_cast<LPARAM>(scroll));
    NMCUSTOMDRAW draw{};draw.hdr.hwndFrom=GetDlgItem(app->MainWindow(),panel::kPlayButton);
    draw.hdr.idFrom=panel::kPlayButton;draw.hdr.code=NM_CUSTOMDRAW;draw.dwDrawStage=CDDS_PREPAINT;
    draw.hdc=GetDC(draw.hdr.hwndFrom);GetClientRect(draw.hdr.hwndFrom,&draw.rc);
    SendMessageW(app->MainWindow(),WM_NOTIFY,draw.hdr.idFrom,reinterpret_cast<LPARAM>(&draw));ReleaseDC(draw.hdr.hwndFrom,draw.hdc);
    Check(Count(ui_metrics::Scene)==scene,"WM_PAINT never renders synchronously");
    for(unsigned i=0;i<4;++i) Tick(app);
    Check(Count(ui_metrics::Scene)==scene && Count(ui_metrics::EffectBegin)==effect && Count(ui_metrics::Present)==present && Count(ui_metrics::Reset)==reset,
        "pure UI paint, passive pointer motion and timeline row scroll add no scene work");
    updates::ObserveMessage(app,WM_MOUSEMOVE,MK_RBUTTON,0);
    Check(app->MessageSeen()==1,"pressed pointer motion still requests scene work");
    app->MessageSeen()=0;
    const RECT viewport=FramePresentationRect(app);
    const auto physics=Count(ui_metrics::Physics);
    const auto frame=app->CurrentFrame();
    const auto cursor=app->PlaybackCursorSeconds();
    app->state.scrollCbSize = 0;
    for(unsigned i=0;i<8;++i) Paint(app,viewport);
    Check(app->state.scrollCbSize==0,"viewport-only exposure bypasses editor chrome and timeline scrollbar work");
    Paint(app,ui);
    Check(app->state.scrollCbSize==sizeof(SCROLLINFO),"editor damage still refreshes chrome and timeline scrollbar");
    Check(Count(ui_metrics::Scene)==scene,"viewport exposure only queues recovery");
    Tick(app);
    Check(Count(ui_metrics::Scene)==scene+1 && Count(ui_metrics::Present)==present+1,"coalesced exposure renders and presents one valid replacement frame");
    for(unsigned i=0;i<4;++i) Tick(app);
    Check(Count(ui_metrics::Scene)==scene+1,"exposure recovery does not restart the two-pass edit gate");
    Check(Count(ui_metrics::Physics)==physics && app->CurrentFrame()==frame && app->PlaybackCursorSeconds()==cursor,
        "exposure recovery does not enter physics or advance animation time");
    Check(body.getWorldTransform()==transform && body.getLinearVelocity()==btVector3(1,0,0),"exposure preserves a live dynamic rigid body's transform and velocity");
    CheckCoveredRepaint(app);
    const auto failedPresent=Count(ui_metrics::Present);
    rejectRender=true;updates::RequestViewport(app);Tick(app);
    Check(Count(ui_metrics::Present)==failedPresent,"failed exposure never presents an invalid discarded backbuffer");
    rejectRender=false;Tick(app);
    Check(Count(ui_metrics::Present)==failedPresent+1,"failed exposure retains its render request for the next safe point");
    auto before=Count(ui_metrics::Scene);
    EnableWindow(app->MainWindow(),FALSE);Paint(app,viewport);Tick(app);
    Check(Count(ui_metrics::Scene)==before,"disabled modal owner retains requests without rendering");
    EnableWindow(app->MainWindow(),TRUE);Tick(app);
    Check(Count(ui_metrics::Scene)==before+1,"modal owner resume consumes retained recovery");
    before=Count(ui_metrics::Scene);available=false;
    updates::RequestViewport(app,true);Tick(app);
    Check(Count(ui_metrics::Scene)==before && updates::WaitMilliseconds(app)>0,"hidden viewport retains work without a busy wait");
    available=true;Tick(app);
    Check(Count(ui_metrics::Scene)==before+1,"restored viewport processes latest geometry");
    before=Count(ui_metrics::Scene);updates::RequestViewport(app);
    { updates::MessageScope dispatch;Tick(app);Check(updates::WaitMilliseconds(app)>0,"nested modal dispatch backs off its timer"); }
    Check(Count(ui_metrics::Scene)==before,"ordinary nested dispatch cannot run a frame");
    Tick(app);Check(Count(ui_metrics::Scene)==before+1,"outer safe point drains deferred work");
    before=Count(ui_metrics::Scene);updates::RequestViewport(app);
    { updates::FrameScope frame;Tick(app);FrameDriver(app);Check(updates::WaitMilliseconds(app)>0,"active frame has a bounded wait"); }
    Check(Count(ui_metrics::Scene)==before,"both scheduler and frame driver reject recursive execution");
    Tick(app);Check(Count(ui_metrics::Scene)==before+1,"reentrant request survives until next safe point");
    before=Count(ui_metrics::Scene);updates::RequestViewport(app);
    { updates::MessageScope loop; updates::ObserveMessage(app,WM_ENTERSIZEMOVE,0,0);Tick(app);updates::ObserveMessage(app,WM_EXITSIZEMOVE,0,0); }
    Check(Count(ui_metrics::Scene)==before+1,"native move-size loop uses the same bounded safe point");
    Tick(app);
    Check(Count(ui_metrics::Reset)==reset,"UI and exposure cases do not reset the device");
    before=Count(ui_metrics::Physics);
    RECT bounds{};GetWindowRect(app->MainWindow(),&bounds);
    SetWindowPos(app->MainWindow(),nullptr,0,0,bounds.right-bounds.left-8,bounds.bottom-bounds.top,
        SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    Tick(app);
    Check(Count(ui_metrics::Physics)==before && app->CurrentFrame()==frame && app->PlaybackCursorSeconds()==cursor,
        "stopped window resize redraws without physics or animation advance");
    Check(body.getWorldTransform()==transform && body.getLinearVelocity()==btVector3(1,0,0),"window resize preserves the live rigid body");
    before=Count(ui_metrics::Scene);
    { ScopedSceneMutation mutation(*app);updates::RequestViewport(app);Tick(app);
      Check(Count(ui_metrics::Scene)==before && updates::WaitMilliseconds(app)>0,"scene mutation retains requests with a bounded wait"); }
    for(unsigned i=0;i<4;++i) Tick(app);
    before=Count(ui_metrics::Scene);
    { bake::ScopedUiLock lock(nullptr);updates::RequestViewport(app);Tick(app);
      Check(Count(ui_metrics::Scene)==before && updates::WaitMilliseconds(app)>0,"bake lock retains requests with a bounded wait"); }
    Tick(app);Check(Count(ui_metrics::Scene)>before,"unlock resumes pending viewport work");
    SetWindowTextW(GetDlgItem(app->MainWindow(),panel::kPlayStartFrameEdit),L"0");
    SetWindowTextW(GetDlgItem(app->MainWindow(),panel::kPlayStopFrameEdit),L"120");
    app->PlaybackLoopEnabled()=0;app->PlaybackStartsAtCurrentFrame()=0;app->MilliToSec()=.001f;
    CommandDispatch(GetDlgItem(app->MainWindow(),panel::kPlayButton),MAKEWPARAM(408,BN_CLICKED));
    Check(app->PlaybackActive()!=0,"production play command starts playback");
    before=Count(ui_metrics::Scene);
    for(unsigned i=0;i<8;++i){Sleep(20);Tick(app);}
    Check(app->PlaybackCursorSeconds()>0 && Count(ui_metrics::Scene)>before,"unified clock advances playback and renders while no window messages arrive");
    Check(!(body.getWorldTransform()==transform),"playback still advances the dynamic rigid body");
    CheckMovePlayback(app);
    app->PlaybackActive()=0;StopPlayback(app);world->removeRigidBody(&body);
    CheckFrameKeyRepeat(app);
    CheckNativePreviewBackpressure(app,ui);
    CheckViewportComposition(app);
    exposureResult = ExposureResult::Recovered;
    CheckLegacyViewportBackpressure(app, ui);
    exposureResult = ExposureResult::Actual;
    auto* target = reinterpret_cast<void*>(&legacy_mmd_plugin::PresentEditorViewport);
    Check(MH_DisableHook(target) == MH_OK && MH_RemoveHook(target) == MH_OK,
          "restore the real editor presentation result");
    std::printf("Hidden DX9 simulated recoveries=%u\n", simulatedRecoveries);
    CheckEarlyPlaybackWake(app);
    CheckModalWakeTimer(app);
    std::printf("METRICS paint=%llu scene=%llu effectBegin=%llu reset=%llu present=%llu\n",
        Count(ui_metrics::Paint),Count(ui_metrics::Scene),Count(ui_metrics::EffectBegin),Count(ui_metrics::Reset),Count(ui_metrics::Present));
    updates::Shutdown(app);available=false;
}
}
