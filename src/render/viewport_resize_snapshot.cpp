#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d9on12.h>
#include <wrl/client.h>
#include <cstdint>
#include <utility>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/viewport_resize_snapshot.hpp"
#include "../window/viewport_resize_layers.hpp"

namespace mikumikustudio::viewport_resize_snapshot {
namespace {
using Microsoft::WRL::ComPtr;
bool CreateCopyChain(IDirect3DDevice9* device, HWND window, UINT width, UINT height, D3DFORMAT format,
                     UINT interval, ComPtr<IDirect3DSwapChain9>& chain, ComPtr<IDirect3DSurface9>& back) noexcept {
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.hDeviceWindow = window;
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = format;
    pp.BackBufferCount = 1;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.PresentationInterval = interval;
    return SUCCEEDED(device->CreateAdditionalSwapChain(&pp, &chain)) && chain &&
        SUCCEEDED(chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back)) && back;
}

HRESULT PresentCopyChain(IDirect3DSwapChain9* chain, HWND window, const RECT& target) noexcept {
    const auto hr = chain->Present(nullptr, &target, window, nullptr, D3DPRESENT_DONOTWAIT);
    if (hr == D3DERR_INVALIDCALL || hr == D3DERR_NOTAVAILABLE || hr == E_NOTIMPL)
        return chain->Present(nullptr, &target, window, nullptr, 0);
    return hr;
}

struct Surface {
    ComPtr<IDirect3DSwapChain9> chain;
    ComPtr<IDirect3DSurface9> value;
    UINT width{}, height{};
    D3DFORMAT format = D3DFMT_UNKNOWN;

    bool Ensure(IDirect3DDevice9* device, UINT w, UINT h, D3DFORMAT f, HWND window = nullptr,
                UINT interval = D3DPRESENT_INTERVAL_DEFAULT) noexcept {
        if (value && w == width && h == height && f == format && bool(chain) == bool(window)) return true;
        value.Reset();
        chain.Reset();
        if (window) {
            if (!CreateCopyChain(device, window, w, h, f, interval, chain, value)) {
                value.Reset();
                chain.Reset();
                return false;
            }
        } else if (FAILED(device->CreateRenderTarget(w, h, f, D3DMULTISAMPLE_NONE, 0, FALSE, &value, nullptr)) || !value) {
            return false;
        }
        width = w; height = h; format = f;
        return true;
    }
};

struct FrozenFrame {
    ComPtr<IDirect3DSwapChain9> chain;
    RECT extent{};
};
enum class Backend { Unchecked, Classic, Unsupported };
struct Cache {
    MMDApp* app{};
    HWND window{};
    std::uint64_t scene{};
    IDirect3DDevice9* device{}; // Cleared before Reset or renderer destruction.
    Backend backend = Backend::Unchecked;
    bool needsCopyChain{};
    UINT interval = D3DPRESENT_INTERVAL_DEFAULT;
    RECT preparedFrame{};
    bool prepared{}, lastValid{};
    Surface resolve, candidate, last;
    FrozenFrame frozen;
};
thread_local Cache cache;
// Replacing a surface, clearing a scene or resetting a device must not erase
// evidence of copies already performed by this editor during a measurement.
thread_local MMDApp* statisticsOwner{};
thread_local Statistics statistics;
Statistics& TransfersFor(MMDApp* app) noexcept {
    if (statisticsOwner != app) {
        statisticsOwner = app;
        statistics = {};
    }
    return statistics;
}

HWND EditorWindow(MMDApp* app) noexcept {
    if (!app || app->FullscreenMode() || app->RecordingWindow()) return nullptr;
    return app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
}
bool Current(MMDApp* app) noexcept {
    return app && cache.app == app && cache.window && cache.window == EditorWindow(app) &&
           cache.scene == app->SceneGeneration();
}
}

Statistics Counters(MMDApp* app) noexcept {
    return app && app == statisticsOwner ? statistics : Statistics{};
}

void Clear(MMDApp* app) noexcept {
    if (cache.app == app) cache = {};
}

void DiscardFrozen(MMDApp* app) noexcept {
    if (cache.app == app) cache.frozen = {};
}

void ResetDevice(MMDApp* app) noexcept {
    if (cache.app != app) return;
    DiscardFrozen(app);
    cache.resolve = {};
    cache.candidate = {};
    cache.last = {};
    cache.device = nullptr;
    cache.backend = Backend::Unchecked;
    cache.needsCopyChain = false;
    cache.prepared = cache.lastValid = false;
}

void Prepare(MMDApp* app, IDirect3DDevice9* device, const RECT& frame) noexcept {
    const auto window = EditorWindow(app);
    if (!Current(app)) {
        cache = {};
        if (!window) return;
        cache.app = app;
        cache.scene = app->SceneGeneration();
        cache.window = window;
    }
    cache.prepared = false;
    if (!device) return;
    if (device != cache.device) {
        ResetDevice(app);
        cache.device = device;
        if (plugins::MmeRenderStatus().actualBackend == MMS_MME_BACKEND_D3D9ON12)
            cache.backend = Backend::Unsupported;
    }
    if (cache.backend == Backend::Unsupported || frame.left < 0 || frame.top < 0 || frame.right <= frame.left || frame.bottom <= frame.top)
        return;
    ComPtr<IDirect3DSurface9> back;
    D3DSURFACE_DESC desc{};
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back ||
        FAILED(back->GetDesc(&desc)) || UINT(frame.right) > desc.Width || UINT(frame.bottom) > desc.Height)
        return;
    if (cache.backend == Backend::Unchecked) {
        ComPtr<IDirect3DDevice9> owner;
        ComPtr<IDirect3DDevice9On12> interop;
        if (FAILED(back->GetDevice(&owner)) || !owner) return;
        // Use the backing device even when the editor has an MME wrapper.
        // A failed probe other than E_NOINTERFACE cannot establish classic DX9.
        if (owner->QueryInterface(IID_PPV_ARGS(&interop)) != E_NOINTERFACE) {
            cache.backend = Backend::Unsupported;
            return;
        }
        ComPtr<IDirect3DSwapChain9> implicit;
        D3DPRESENT_PARAMETERS pp{};
        if (FAILED(owner->GetSwapChain(0, &implicit)) || !implicit || FAILED(implicit->GetPresentParameters(&pp)))
            return;
        if (!pp.Windowed) {
            cache.backend = Backend::Unsupported;
            return;
        }
        // A DISCARD backbuffer (including MSAA) cannot present a source or
        // destination rectangle. Crop directly into a presentable candidate.
        cache.needsCopyChain = pp.SwapEffect != D3DSWAPEFFECT_COPY;
        cache.interval = pp.PresentationInterval;
        cache.backend = Backend::Classic;
    }
    auto* source = back.Get();
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        // The D3D9 resolve must use the full RT dimensions before cropping.
        if (!cache.resolve.Ensure(device, desc.Width, desc.Height, desc.Format) ||
            FAILED(device->StretchRect(source, nullptr, cache.resolve.value.Get(), nullptr, D3DTEXF_NONE)))
            return;
        ++TransfersFor(app).resolves;
        source = cache.resolve.value.Get();
    }
    if (!cache.candidate.Ensure(device, frame.right - frame.left, frame.bottom - frame.top, desc.Format,
                                cache.needsCopyChain ? window : nullptr, cache.interval))
        return;
    cache.prepared = SUCCEEDED(device->StretchRect(source, &frame, cache.candidate.value.Get(), nullptr, D3DTEXF_NONE));
    if (cache.prepared) {
        cache.preparedFrame = frame;
        ++TransfersFor(app).gpuCopies;
    }
}

bool PresentPrepared(MMDApp* app, const RECT& target, HRESULT& result) noexcept {
    if (!Current(app) || cache.backend != Backend::Classic || !cache.needsCopyChain || !cache.prepared ||
        !cache.candidate.chain || !EqualRect(&cache.preparedFrame, &target) ||
        !app->Renderer() || app->Renderer()->device != cache.device)
        return false;
    const auto chain = cache.candidate.chain;
    result = PresentCopyChain(chain.Get(), cache.window, target);
    return true;
}

void Commit(MMDApp* app, bool success) noexcept {
    if (cache.app != app) return;
    const bool captured = std::exchange(cache.prepared, false);
    if (!Current(app)) { Clear(app); return; }
    if (!success) return;
    cache.lastValid = captured;
    if (captured) std::swap(cache.candidate, cache.last);
    DiscardFrozen(app);
}

bool Ready(MMDApp* app) noexcept {
    return Current(app) && cache.backend == Backend::Classic && cache.frozen.chain &&
        app->Renderer() && app->Renderer()->device == cache.device;
}

bool Capture(MMDApp* app) noexcept {
    if (Ready(app)) return true;
    if (!Current(app) || cache.backend != Backend::Classic || !cache.lastValid || !cache.last.value ||
        !app->Renderer() || app->Renderer()->device != cache.device)
        return false;

    const auto last = cache.last;
    const HWND window = cache.window;
    const auto scene = cache.scene;
    // Surface ownership yields the underlying device. Creating and filling
    // this private chain must not dispatch editor/plugin rendering callbacks.
    ComPtr<IDirect3DDevice9> owner;
    if (FAILED(last.value->GetDevice(&owner)) || !owner) return false;
    ComPtr<IDirect3DSwapChain9> chain;
    ComPtr<IDirect3DSurface9> back;
    if (!CreateCopyChain(owner.Get(), window, last.width, last.height, last.format, D3DPRESENT_INTERVAL_IMMEDIATE, chain, back) ||
        FAILED(owner->StretchRect(last.value.Get(), nullptr, back.Get(), nullptr, D3DTEXF_NONE)))
        return false;
    ++TransfersFor(app).gpuCopies;
    if (!Current(app) || cache.window != window || cache.scene != scene || !cache.lastValid ||
        cache.last.value.Get() != last.value.Get() || !app->Renderer() || app->Renderer()->device != cache.device)
        return false;
    cache.frozen.extent = {0, 0, static_cast<LONG>(last.width), static_cast<LONG>(last.height)};
    cache.frozen.chain = std::move(chain);
    return true;
}

bool Present(MMDApp* app, const RECT& target) noexcept {
    if (!Ready(app)) return false;
    const RECT fit = viewport_resize_layers::Fit(cache.frozen.extent, target);
    if (IsRectEmpty(&fit)) return false;
    const auto chain = cache.frozen.chain;
    const HWND window = cache.window;
    const HRESULT result = PresentCopyChain(chain.Get(), window, fit);
    if (cache.frozen.chain.Get() == chain.Get() && Current(app)) {
        if (result == D3DERR_WASSTILLDRAWING) {
            // Keep the same GPU image and ask for a later paint. Do not queue
            // a scene frame or switch to the device's implicit swap chain.
            InvalidateRect(window, &fit, FALSE);
        } else if (FAILED(result) || result == S_PRESENT_MODE_CHANGED) {
            DiscardFrozen(app);
        }
    }
    return result == D3D_OK;
}

bool Paint(MMDApp* app, HDC dc, const RECT& target) noexcept {
    if (!dc || !Ready(app)) return false;
    const RECT fit = viewport_resize_layers::Fit(cache.frozen.extent, target);
    if (IsRectEmpty(&fit)) return false;
    const RECT margins[] = {
        {target.left, target.top, target.right, fit.top}, {target.left, fit.bottom, target.right, target.bottom},
        {target.left, fit.top, fit.left, fit.bottom}, {fit.right, fit.top, target.right, fit.bottom}
    };
    for (const auto& margin : margins)
        if (!IsRectEmpty(&margin)) FillRect(dc, &margin, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    if (RectVisible(dc, &fit)) Present(app, target);
    // Retain ownership even if DONOTWAIT requested a retry or the window is
    // temporarily occluded. GDI paints only the margins outside the scene.
    return Ready(app);
}
}
