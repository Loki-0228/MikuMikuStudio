#include "mikumikustudio/keyboard_input.hpp"
#include "../../src/render/d3d12_viewport_bones.hpp"
#include "../../src/render/d3d12_viewport_indices.hpp"
#include "../../src/render/d3d12_viewport_vertices.hpp"
#include "../../src/render/d3d12_viewport_playback.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/viewport_composition.hpp"
#include <mms/legacy_viewport.h>
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/graphics_runtime.hpp"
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
CompletedFence realCompletedFence = nullptr;
bool previewFenceBusy = false;
UINT64 WINAPI PreviewFence(ID3D12Fence* fence) {
    return previewFenceBusy ? 0 : realCompletedFence(fence);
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
    using Preparation = ViewportBonePreparation;
    ViewportPreparationWorker worker;
    Preparation preparation(worker);
    const Preparation::Pose* pose = nullptr;
    const int slot = kModelSlotCount - 1;
    auto* saved = app->ModelSlot(slot);
    auto model = std::make_unique<mdl::ModelRecord>();
    model->loadComplete = 1;
    model->vertexCount = model->boneCount = model->materialCount = 1;
    mdl::BoneRecord bone{};
    model->boneTable = &bone;
    bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1.f;
    app->ModelSlot(slot) = reinterpret_cast<unsigned char*>(model.get());

    Check(preparation.Poll(*app, pose) && !pose,
          "queue the copied viewport pose and present this frame without it");
    bone.matInit[0] = 1.5f;
    bone.matInit[12] = 3.f;
    const auto deadline = GetTickCount64() + 1500;
    while ((!preparation.Poll(*app, pose) || !pose) && GetTickCount64() < deadline) Sleep(1);
    Check(pose && pose->models[slot].size() == 1, "publish the finished viewport pose");
    const auto& ready = pose->models[slot].front();
    gpu::Bone expected{};
    std::memcpy(expected.matrix, bone.matInit, sizeof(expected.matrix));
    float rotation[4];
    auto& api = d3dx::Get();
    Check(api.Load(), "load the native bone quaternion routine");
    api.quatFromMatrix(rotation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(expected.matrix));
    CompleteGpuBone(expected, rotation);
    Check(std::memcmp(&ready, &expected, sizeof(ready)) == 0,
          "discard the stale pose and match the synchronous affine bone record");
    const Preparation::Pose* cached = nullptr;
    Check(preparation.Poll(*app, cached) && cached == pose, "reuse the current packed bones");

    bone.matInit[12] = 7.f;
    Check(preparation.Poll(*app, cached) && !cached,
          "a stale pose never defers the frame and is packed synchronously");
    app->ModelSlot(slot) = saved;
    model.reset();
    std::puts("PASS viewport bone preparation never defers a frame and survives model removal");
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

void CheckViewportVertexPreparation(MMDApp* app) {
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

    Check(!pollPlayback(), "queue a new vertex snapshot");
    app->ModelSlot(pmdSlot) = savedPmd;
    app->ModelSlot(pmxSlot) = savedPmx;
    pmd.reset();
    pmx.reset();
}

unsigned playbackRetryCalls = 0;
bool simulateSlowPresent = false;
bool PretendPlaybackSampleHeld(MMDApp*) { return true; }
void CountPlaybackRetry(MMDApp* app) {
    ++playbackRetryCalls;
    if (simulateSlowPresent) {
        Sleep(25);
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

    app->FpsLimit() = 100;
    const auto before = app->frameRate.presentedFrames;
    const auto deadline = GetTickCount64() + 600;
    simulateSlowPresent = true;
    while (app->frameRate.presentedFrames == before && GetTickCount64() < deadline) Tick(app);
    simulateSlowPresent = false;
    Check(app->frameRate.presentedFrames == before + 1 && updates::WaitMilliseconds(app) == 0,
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

void Run(MMDApp* app) {
    CheckViewportPlaybackSample(app);
    CheckViewportVertexPreparation(app);
    CheckViewportIndexPreparation();
    CheckViewportBonePreparation(app);
    Hook(&IsWindowVisible,&Visible,&realVisible);
    Hook(&RenderFrameSceneForOutput,&OutputRender,&realOutputRender);
    app->FpsLimit()=1000;app->FrameVolumeControlEnabled()=1;
    Check(updates::Initialize(app),"initialize production update coordinator");
    // Drain startup notifications and the existing two-pass pose gate.
    for(unsigned n=0;n<20;++n) {
        MSG msg{};for(unsigned i=0;i<64 && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i) {TranslateMessage(&msg);DispatchMessageW(&msg);}
        Tick(app);
    }
    Check(app->MessageSeen()==0,"stopped scene reaches a clean render gate");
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
    app->PlaybackActive()=0;StopPlayback(app);world->removeRigidBody(&body);
    CheckFrameKeyRepeat(app);
    CheckNativePreviewBackpressure(app,ui);
    CheckViewportComposition(app);
    CheckLegacyViewportBackpressure(app, ui);
    CheckEarlyPlaybackWake(app);
    std::printf("METRICS paint=%llu scene=%llu effectBegin=%llu reset=%llu present=%llu\n",
        Count(ui_metrics::Paint),Count(ui_metrics::Scene),Count(ui_metrics::EffectBegin),Count(ui_metrics::Reset),Count(ui_metrics::Present));
    updates::Shutdown(app);available=false;
}
}
