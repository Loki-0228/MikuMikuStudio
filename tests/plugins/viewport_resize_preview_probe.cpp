#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/isolated_test_desktop.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/rotation_edit.hpp"
#include "mikumikustudio/ui_metrics.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/viewport_presentation_windows.hpp"
#include "mikumikustudio/viewport_resize_preview.hpp"
#include "mikumikustudio/viewport_resize_snapshot.hpp"
#include "../../src/plugins/history_runtime.hpp"
#include "../../sdk/mms/include/mms/legacy_viewport.h"
#include <d3d9on12.h>
#include <d3d12.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <MinHook.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

using namespace mikumikustudio;
namespace {
void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct BackgroundGuard {
    HHOOK hook{};
    static LRESULT CALLBACK Filter(int code, WPARAM window, LPARAM detail) {
        if (code == HCBT_ACTIVATE || code == HCBT_SETFOCUS) {
            DWORD owner{};
            GetWindowThreadProcessId(reinterpret_cast<HWND>(window), &owner);
            if (owner == GetCurrentProcessId()) return 1;
        } else if (code == HCBT_CREATEWND) {
            auto& creation = *reinterpret_cast<CBT_CREATEWNDW*>(detail);
            if (!(creation.lpcs->style & WS_CHILD) && creation.lpcs->hwndParent != HWND_MESSAGE)
                creation.hwndInsertAfter = HWND_BOTTOM;
        }
        return CallNextHookEx(nullptr, code, window, detail);
    }
    bool Start(const wchar_t* expected) {
        wchar_t name[256]{};
        BOOL input = FALSE;
        const HDESK desk = GetThreadDesktop(GetCurrentThreadId());
        if (!GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), nullptr) ||
            !GetUserObjectInformationW(desk, UOI_IO, &input, sizeof(input), nullptr) ||
            !input || std::wcscmp(expected, name) || !_wcsicmp(name, L"Winlogon") ||
            !_wcsicmp(name, L"Screen-saver")) return false;
        hook = SetWindowsHookExW(WH_CBT, Filter, nullptr, GetCurrentThreadId());
        if (!hook) return false;
        std::printf("Verified background-noactivate desktop: %ls UOI_IO=1 CBT=installed\n", name);
        return true;
    }
    ~BackgroundGuard() { if (hook) UnhookWindowsHookEx(hook); }
};
auto SceneCount() { return ui_metrics::counts[ui_metrics::Scene].load(); }
HWND VisibleChild(HWND parent, const wchar_t* windowClass) {
    for (HWND child = nullptr; (child = FindWindowExW(parent, child, windowClass, nullptr)) != nullptr;)
        if (IsWindowVisible(child)) return child;
    return nullptr;
}
struct PreserveLastError {
    DWORD value = GetLastError();
    ~PreserveLastError() { SetLastError(value); }
};
// Observe the HRESULT returned by the ordinary editor Present, without sending
// an extra Present or changing how the host classifies a positive status.
struct PresentTrace {
    inline static decltype(&legacy_mmd_plugin::PresentEditorViewport) original = nullptr;
    inline static MmsLegacyEditorViewportPresentFnV1 originalInteractive = nullptr;
    inline static MmsLegacyViewportCompositionFnV1 originalComposition = nullptr;
    inline static HRESULT last = E_PENDING;
    inline static unsigned long long calls = 0, successes = 0, occluded = 0, dxgiOccluded = 0, otherPositive = 0;
    inline static DWORD on12UiThread = 0;
    inline static unsigned long long interactiveTrue = 0, interactiveFalse = 0, attachments = 0;
    inline static int lastInteractive = -1, lastVisibleChildren = -1;
    inline static HRESULT lastAttachment = E_PENDING;
    void* targets[3]{};
    unsigned targetCount = 0;

    static void ObserveChildren(HWND window) noexcept {
        if (!on12UiThread || !window) return;
        PreserveLastError preserve;
        const bool on12 = VisibleChild(window, viewport_presentation_windows::kOn12Scene) != nullptr;
        const bool native = VisibleChild(window, viewport_presentation_windows::kNativeScene) != nullptr;
        const int mask = int(on12) | (int(native) << 1);
        if (mask != lastVisibleChildren)
            std::printf("On12 visible children on12=%d native=%d\n", int(on12), int(native));
        lastVisibleChildren = mask;
    }
    static BOOL __cdecl ObserveInteractive(IDirect3DDevice9* device, HWND window,
            const RECT* source, const RECT* destination) noexcept {
        const BOOL recognized = originalInteractive(device, window, source, destination);
        if (GetCurrentThreadId() == on12UiThread) {
            const int interactive = recognized != FALSE;
            if (interactive) ++interactiveTrue; else ++interactiveFalse;
            if (lastInteractive != interactive) {
                PreserveLastError preserve;
                std::printf("On12 editor scope interactive=%d true=%llu false=%llu\n",
                    interactive, interactiveTrue, interactiveFalse);
                lastInteractive = interactive;
            }
        }
        return recognized;
    }
    static HRESULT __cdecl ObserveComposition(const void* owner, HWND window,
            const RECT* destination, IUnknown* content) noexcept {
        const auto attached = originalComposition(owner, window, destination, content);
        if (content && GetCurrentThreadId() == on12UiThread) {
            ++attachments;
            if (attachments == 1 || attached != lastAttachment) {
                PreserveLastError preserve;
                if (attachments == 1) {
                    Microsoft::WRL::ComPtr<IDXGISwapChain1> chain;
                    DXGI_SWAP_CHAIN_DESC1 desc{};
                    const auto query = content->QueryInterface(IID_PPV_ARGS(&chain));
                    const auto description = SUCCEEDED(query) && chain ? chain->GetDesc1(&desc) : E_NOINTERFACE;
                    std::printf("On12 composition chain queryHr=%08lX descHr=%08lX swapEffect=%u format=%u size=%ux%u\n",
                        DWORD(query), DWORD(description), unsigned(desc.SwapEffect), unsigned(desc.Format), desc.Width, desc.Height);
                }
                std::printf("On12 composition attachedHr=%08lX calls=%llu\n", DWORD(attached), attachments);
                lastAttachment = attached;
            }
        }
        return attached;
    }
    static HRESULT Observe(IDirect3DDevice9* device, const RECT& viewport, HWND window, MMDApp* app) noexcept {
        const auto hr = original(device, viewport, window, app);
        ++calls;
        successes += hr == D3D_OK;
        occluded += hr == S_PRESENT_OCCLUDED;
        dxgiOccluded += hr == DXGI_STATUS_OCCLUDED;
        otherPositive += hr > 0 && hr != S_PRESENT_OCCLUDED && hr != DXGI_STATUS_OCCLUDED;
        if (hr != last) {
            PreserveLastError preserve;
            std::printf("DX9 editor Present hr=%08lX call=%llu\n", static_cast<DWORD>(hr), calls);
            ObserveChildren(window);
        }
        last = hr;
        return hr;
    }
    template<class Fn> void Add(void* entry, Fn observer, Fn* trampoline) {
        Check(entry && MH_CreateHook(entry, reinterpret_cast<void*>(observer),
            reinterpret_cast<void**>(trampoline)) == MH_OK, "create presentation observer at executable entry");
        targets[targetCount++] = entry;
        Check(MH_EnableHook(entry) == MH_OK, "enable presentation observer");
    }
    void Install(bool on12) {
        const auto initialized = MH_Initialize();
        Check(initialized == MH_OK || initialized == MH_ERROR_ALREADY_INITIALIZED, "initialize DX9 result observer");
        if (on12) {
            on12UiThread = GetCurrentThreadId();
            const auto executable = GetModuleHandleW(nullptr);
            Add(reinterpret_cast<void*>(GetProcAddress(executable, MMS_LEGACY_EDITOR_VIEWPORT_PRESENT_V1_EXPORT)),
                &ObserveInteractive, &originalInteractive);
            Add(reinterpret_cast<void*>(GetProcAddress(executable, MMS_LEGACY_VIEWPORT_COMPOSITION_V1_EXPORT)),
                &ObserveComposition, &originalComposition);
        }
        Add(reinterpret_cast<void*>(&legacy_mmd_plugin::PresentEditorViewport), &Observe, &original);
    }
    ~PresentTrace() {
        while (targetCount) {
            const auto entry = targets[--targetCount];
            MH_DisableHook(entry);
            MH_RemoveHook(entry);
        }
        if (on12UiThread) std::printf("On12 route totals interactiveTrue=%llu interactiveFalse=%llu attachments=%llu\n",
            interactiveTrue, interactiveFalse, attachments);
    }
};
void WriteTransfers(std::ofstream& samples, MMDApp& app) {
    const auto counters = viewport_resize_snapshot::Counters(&app);
    samples << '\t' << counters.gpuCopies << '\t' << counters.resolves << '\t' << counters.cpuReadbacks << std::endl;
}
void CheckOn12Device(MMDApp& app) {
    const auto status = plugins::MmeRenderStatus();
    std::printf("MME startup requested=%u actual=%u reason=%u\n", status.requestedBackend, status.actualBackend, status.reason);
    Check(status.startupRequestEnabled && status.mmeLoaded && status.bridgeSupported &&
        status.requestedBackend == MMS_MME_BACKEND_D3D9ON12 && status.actualBackend == MMS_MME_BACKEND_D3D9ON12 &&
        status.reason == MMS_MME_ON12_ACTIVE, "the original MME and dx12mmepatch must confirm the shared On12 device");
    Microsoft::WRL::ComPtr<IDirect3DDevice9On12> interop;
    Microsoft::WRL::ComPtr<ID3D12Device> gpu;
    Check(app.Renderer() && app.Renderer()->device && SUCCEEDED(app.Renderer()->device->QueryInterface(IID_PPV_ARGS(&interop))) &&
        interop && SUCCEEDED(interop->GetD3D12Device(IID_PPV_ARGS(&gpu))) && gpu, "query D3D12 device from the active editor device");
    const auto luid = gpu->GetAdapterLuid();
    std::printf("Verified On12 adapter: %08x:%08x\n", unsigned(luid.HighPart), unsigned(luid.LowPart));
    const auto* slots = *reinterpret_cast<const void* const* const*>(app.Renderer()->device);
    HMODULE module{};
    std::vector<wchar_t> path(32768);
    DWORD length = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(slots[17]), &module))
        length = GetModuleFileNameW(module, path.data(), DWORD(path.size()));
    std::printf("On12 device Present vtable[17]=%p module=%ls\n", slots[17],
        length && length < path.size() ? path.data() : L"<unavailable>");
}

void CheckOn12Retained(MMDApp& app, const std::string& step) {
    const HWND window = app.MainWindow();
    Check(viewport_resize_preview::Frozen(&app) && !VisibleChild(window, viewport_presentation_windows::kNativeScene),
        "On12 drag must retain its own presented layer");
    const HWND child = VisibleChild(window, viewport_presentation_windows::kOn12Scene);
    // The classic COPY swap chain excludes On12. With both scene child classes
    // absent, Freeze can only succeed by retaining the published DComp visual.
    if (child) Check(GetPropW(child, L"MMS.ViewportResizeLayer") != nullptr, "On12 child belongs to the active resize");
    std::printf("On12 retained %s %s\n", step.c_str(), child ? "child" : "dcomp");
}

auto EditState(MMDApp& app) {
    auto* model = mdl::Mdl(app.SelectedModel());
    Check(model != nullptr, "fixture model must remain selected");
    const auto* journal = plugins::NativeHistory(&app);
    return std::make_tuple(app.CurrentFrame(), app.SceneRevision(), int(app.SceneModified()), model,
        model->undoState[0], model->undoState[1], journal,
        journal ? journal->UndoCount() : 0, journal ? journal->RedoCount() : 0);
}
void PumpOne(MMDApp& app) {
    MSG msg{};
    if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        Check(msg.message != WM_QUIT, "unexpected quit during resize");
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    updates::SafePoint(&app);
}
void WaitFrame(MMDApp& app, std::uint64_t previous, std::uint64_t previousScene, std::uint64_t previousEditorSuccesses) {
    const auto started = GetTickCount64(), until = started + 60000;
    auto nextReport = started + 1000;
    const auto pending = [&] {
        return app.frameRate.presentedFrames <= previous || SceneCount() <= previousScene ||
            (PresentTrace::original && PresentTrace::successes <= previousEditorSuccesses);
    };
    const auto report = [&](const char* label) {
        const HWND window = app.MainWindow();
        RECT region{};
        const bool renderable = FrameViewportRenderable(&app, &region);
        PresentTrace::ObserveChildren(window);
        std::printf("WaitFrame %s ms=%llu scene=%llu->%llu presented=%llu->%llu ready=%d messageSeen=%d layoutReady=%d "
            "visible=%d iconic=%d enabled=%d renderable=%d viewport=%ld,%ld,%ld,%ld timeline=%d fpsFrames=%u "
            "driver=%llu successfulStatusPresents=%llu editorPresentCalls=%llu ok=%llu occluded=%llu dxgiOccluded=%llu otherPositive=%llu lastHr=%08lX\n",
            label, GetTickCount64() - started, previousScene, SceneCount(), previous, app.frameRate.presentedFrames,
            int(app.frameRate.ready), int(app.MessageSeen()), int(app.WindowLayoutReady()), IsWindowVisible(window),
            IsIconic(window), IsWindowEnabled(window), int(renderable), region.left, region.top, region.right, region.bottom,
            int(app.CurrentFrame()), app.frameRate.frames, ui_metrics::counts[ui_metrics::FrameDriver].load(),
            ui_metrics::counts[ui_metrics::Present].load(), PresentTrace::calls, PresentTrace::successes,
            PresentTrace::occluded, PresentTrace::dxgiOccluded, PresentTrace::otherPositive, static_cast<DWORD>(PresentTrace::last));
    };
    while (pending() && GetTickCount64() < until) {
        PumpOne(app);
        if (pending() && GetTickCount64() >= nextReport) {
            report("pending");
            nextReport = GetTickCount64() + 1000;
        }
        if (pending()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 8, QS_ALLINPUT);
    }
    if (pending()) report("timeout");
    Check(!pending(), "ordinary message pump did not present the next live scene frame");
}
void LiveBackground(MMDApp& app, bool dark) {
    const auto before = app.frameRate.presentedFrames;
    const auto scenes = SceneCount();
    const auto editorSuccesses = PresentTrace::successes;
    app.state.blackBackgroundEnabled = dark;
    Check(InvalidateRect(app.MainWindow(), &app.ViewportRect(), FALSE), "expose live viewport");
    UpdateWindow(app.MainWindow());
    WaitFrame(app, before, scenes, editorSuccesses);
}

struct Geometry { RECT area, scene; };
Geometry MeasuredLayout(MMDApp& app) {
    RECT client{};
    Check(GetClientRect(app.MainWindow(), &client), "measure real client");
    const auto bars = MainPanelLayout(&app, client.bottom);
    const auto rows = FitViewportToolbarRows(bars.bottomTop, ui_scale::Percent());
    FrameViewportGeometry geometry{};
    Check(CalculateFrameViewport(client, app.SidebarWidth(), plugins::ToolbarHeight(&app),
        FrameViewportMode::Docked, app.RenderWidth(), app.RenderHeight(), geometry,
        plugins::PropertyAreaHeight(&app), plugins::LeftAreaWidth(&app), plugins::RightAreaWidth(&app),
        bars.bottomExtra, rows), "compute actual docked layout without using the live GPU viewport");
    const bool modelPanel = app.state.optflag[0] == 0;
    const auto panels = MakeViewportPanelLayout(geometry.available, geometry.scene, true, modelPanel,
        modelPanel ? ViewportScaleCaptionWidth(&app) : 36, rows, rotation_edit::QuaternionInput());
    return {panels.overlay, FitViewportPanelScene(geometry, panels, app.RenderWidth(), app.RenderHeight())};
}

// Capture the composite displayed by the window. A GPU backbuffer read cannot
// establish that a retained image was actually painted on top of the viewport.
struct Surface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    ~Surface() {
        if (dc && old && old != HGDI_ERROR) SelectObject(dc, old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
};
enum class Background { ObserveOnce, White, Black };
bool ContainsLiveFrame(const DWORD* pixels, int pitch, RECT scene, Background expected) {
    InflateRect(&scene, -(scene.right - scene.left) / 5, -(scene.bottom - scene.top) / 5);
    unsigned matching = 0, blue = 0, total = 0;
    for (LONG y = scene.top; y < scene.bottom; y += 3) {
        const auto* row = pixels + size_t(y) * pitch;
        for (LONG x = scene.left; x < scene.right; x += 3) {
            const DWORD pixel = row[x];
            const int r = (pixel >> 16) & 255, g = (pixel >> 8) & 255, b = pixel & 255;
            ++total;
            blue += b > 90 && b > r + 45 && b > g + 40;
            matching += expected == Background::White ? (std::min)({r, g, b}) > 218 : (std::max)({r, g, b}) < 37;
        }
    }
    return matching > total / 2 && blue >= 4;
}
void Capture(MMDApp& app, const std::string& name, std::ofstream& samples, Background expected = Background::ObserveOnce) {
    const HWND window = app.MainWindow();
    RECT client{};
    const auto [area, scene] = MeasuredLayout(app);
    Check(GetClientRect(window, &client) && !IsRectEmpty(&area) && !IsRectEmpty(&scene) &&
        area.left >= 0 && area.top >= 0 && area.right <= client.right && area.bottom <= client.bottom,
        "capture bounds must be inside the actual client");
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -client.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    Surface surface;
    surface.dc = CreateCompatibleDC(nullptr);
    void* storage = nullptr;
    surface.bitmap = CreateDIBSection(surface.dc, &info, DIB_RGB_COLORS, &storage, nullptr, 0);
    Check(surface.dc && surface.bitmap && storage, "allocate client capture surface");
    surface.old = SelectObject(surface.dc, surface.bitmap);
    Check(surface.old && surface.old != HGDI_ERROR, "select client capture surface");
    const auto scenes = SceneCount();
    const auto presents = app.frameRate.presentedFrames;
    const auto w = area.right - area.left, h = area.bottom - area.top;
    const int stride = (std::max)(1L, ((std::max)(w, h) + 639) / 640);
    const int width = (w + stride - 1) / stride, height = (h + stride - 1) / stride;
    std::vector<char> row(size_t(width) * 3);
    auto* data = static_cast<DWORD*>(storage);
    const auto writeImage = [&](const std::string& stem) {
        std::ofstream image(stem + ".ppm", std::ios::binary);
        image << "P6\n" << width << ' ' << height << "\n255\n";
        for (int y = 0; y < height; ++y) {
            const auto* line = data + size_t(area.top + stride * y) * client.right + area.left;
            for (int x = 0; x < width; ++x) {
                const DWORD p = line[x * stride];
                row[3*x] = char(p >> 16); row[3*x+1] = char(p >> 8); row[3*x+2] = char(p);
            }
            image.write(row.data(), row.size());
        }
        image.close();
        Check(bool(image), "write capture");
    };
    unsigned attempts = 0;
    HRESULT flush;
    bool matched;
    const auto deadline = GetTickCount64() + 400;
    do {
        ++attempts;
        flush = DwmFlush();
        std::fill_n(data, size_t(client.right) * client.bottom, DWORD{0x7F7F7F});
        Check(PrintWindow(window, surface.dc, 3) && GdiFlush(), "capture composed client with PrintWindow");
        Check(SceneCount() == scenes && app.frameRate.presentedFrames == presents,
            "compositor observation advanced the editor frame");
        matched = expected == Background::ObserveOnce || ContainsLiveFrame(data, client.right, scene, expected);
        if (matched) break;
        if (attempts == 1) writeImage(name + "-first-observation");
        if (attempts >= 12 || GetTickCount64() >= deadline) break;
        Sleep(8); // Let the compositor catch up without dispatching input, painting, or scheduling a frame.
    } while (true);
    writeImage(name);
    samples << name << '\t' << stride << '\t' << area.left << '\t' << area.top << '\t' << area.right << '\t' << area.bottom
        << '\t' << scene.left << '\t' << scene.top << '\t' << scene.right << '\t' << scene.bottom
        << '\t' << scenes << '\t' << presents << '\t' << attempts << '\t' << static_cast<DWORD>(flush);
    WriteTransfers(samples, app);
    if (!matched) {
        std::fprintf(stderr, "Capture %s: %u PrintWindow attempts, DwmFlush=%08lX\n", name.c_str(), attempts,
            static_cast<DWORD>(flush));
    }
    Check(bool(samples), "write capture geometry and scene counters");
    Check(matched, "composed image did not reach the requested live frame during bounded observation");
}

enum class Grip { Sidebar, Bottom, Window };
enum class Ending { Commit, Escape, CaptureLoss, CancelMode };
void Gesture(MMDApp& app, std::ofstream& samples, const char* id, Grip grip, Ending ending) {
    const HWND window = app.MainWindow();
    const bool on12 = plugins::MmeRenderStatus().actualBackend == MMS_MME_BACKEND_D3D9ON12;
    const std::string prefix = id;
    LiveBackground(app, false);
    Capture(app, prefix + "-baseline", samples, Background::White);
    const auto state = EditState(app);
    RECT client{}, outer{};
    Check(GetClientRect(window, &client) && GetWindowRect(window, &outer), "read gesture geometry");
    const RECT initialScene = app.ViewportRect(), initialArea = FramePresentationRect(&app);
    const auto initialLayout = MeasuredLayout(app);
    Check(EqualRect(&initialArea, &initialLayout.area) && EqualRect(&initialScene, &initialLayout.scene),
        "stable presented source matches the independently measured complete viewport");
    const int initialSide = app.SidebarWidth(), initialBottom = MainPanelLayout(&app, client.bottom).bottomTop;
    POINT pointer{grip == Grip::Sidebar ? initialSide + 3 : (initialSide + client.right)/2,
        grip == Grip::Sidebar ? 100 : initialBottom + 1};
    const POINT down = pointer;
    const auto moveWindow = [&](int dx, int dy) {
        Check(SetWindowPos(window, nullptr, 0, 0, outer.right - outer.left + dx, outer.bottom - outer.top + dy,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "send real client size change");
    };
    const auto scenes = SceneCount();
    if (grip == Grip::Window) {
        SendMessageW(window, WM_ENTERSIZEMOVE, 0, 0);
    } else {
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pointer.x, pointer.y));
        Check(GetCapture() == window && (grip == Grip::Sidebar ? app.SidebarResizeDragging() != 0 :
            app.bottomPanelSizing.dragging == kBottomHeightGrip), "press the displayed divider");
    }
    app.state.blackBackgroundEnabled = true; // Next real render is visually distinguishable from the retained frame.
    for (int index = 0; index < 3; ++index) {
        if (grip == Grip::Window) {
            constexpr POINT sizes[]{{-120, 35}, {30, -130}, {-75, -40}};
            moveWindow(sizes[index].x, sizes[index].y);
        } else {
            constexpr int offsets[]{45, 120, 72};
            if (grip == Grip::Sidebar) pointer.x = down.x + offsets[index];
            else pointer.y = down.y - offsets[index];
            SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(pointer.x, pointer.y));
            Check(GetCapture() == window, "divider retains mouse capture");
        }
        const RECT area = MeasuredLayout(app).area;
        Check(!EqualRect(&area, &initialArea), "live drag must change the presented viewport");
        Check(InvalidateRect(window, &area, TRUE), "expose dragged viewport");
        UpdateWindow(window);
        const std::string step = prefix + "-step" + std::to_string(index);
        if (on12) CheckOn12Retained(app, step);
        Capture(app, step + "-paint", samples);
        // Service the usual coordinator wakeups while input is still held.
        const auto until = GetTickCount64() + 40;
        do { PumpOne(app); MsgWaitForMultipleObjects(0, nullptr, FALSE, 3, QS_ALLINPUT); }
        while (GetTickCount64() < until);
        Capture(app, step + "-tick", samples);
        Check(SceneCount() == scenes && EditState(app) == state, "drag rendered or changed the underlying scene or its history");
    }
    const auto lastFrame = app.frameRate.presentedFrames;
    const auto lastEditorSuccesses = PresentTrace::successes;
    if (grip == Grip::Window) {
        if (ending != Ending::Commit) moveWindow(0, 0); // Windows restores the original size before leaving a cancelled sizing loop.
        SendMessageW(window, WM_EXITSIZEMOVE, 0, 0);
    } else if (ending == Ending::Commit) {
        SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(pointer.x, pointer.y));
    } else if (ending == Ending::CaptureLoss) {
        Check(ReleaseCapture(), "transfer mouse capture away from divider");
    } else if (ending == Ending::Escape) {
        SendMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
    } else {
        SendMessageW(window, WM_CANCELMODE, 0, 0);
    }
    Check(GetCapture() != window && !app.SidebarResizeDragging() && app.bottomPanelSizing.dragging < 0,
        "gesture ends and releases all divider ownership");
    if (ending != Ending::Commit) {
        const auto restored = MeasuredLayout(app);
        Check(EqualRect(&restored.area, &initialArea) && EqualRect(&restored.scene, &initialScene),
            "cancel restores the exact viewport");
    }
    WaitFrame(app, lastFrame, scenes, lastEditorSuccesses);
    const auto live = MeasuredLayout(app);
    const auto presented = FramePresentationRect(&app);
    Check(EqualRect(&presented, &live.area) && EqualRect(&app.ViewportRect(), &live.scene),
        "first live frame uses the latest layout");
    Capture(app, prefix + "-released", samples, Background::Black);
    Check(SceneCount() > scenes && EditState(app) == state, "first live frame resumes without editing authoring state");
    // Give every independent gesture the same initial viewport.
    if (grip == Grip::Window) moveWindow(0, 0);
}
}

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if ((argc != 4 && argc != 6) ||
        (std::wcscmp(argv[2], L"dx9") && std::wcscmp(argv[2], L"dx12") && std::wcscmp(argv[2], L"on12"))) return 2;
    const bool background = argc == 6 && std::wcscmp(argv[5], L"background-noactivate") == 0;
    if (argc == 6 && (std::wcscmp(argv[4], L"--ui-mode") || (!background && std::wcscmp(argv[5], L"private")))) return 2;
    BackgroundGuard guard;
    if (background) {
        if (!guard.Start(argv[3])) {
            std::fputs("FAIL expected input desktop and installed no-activation hook before editor startup\n", stderr);
            return 2;
        }
    } else {
        if (!isolated_test_desktop::Start(argv[3], 0, nullptr).runHere) return 2;
        std::printf("Verified non-input desktop: %ls\n", argv[3]);
    }
    const bool dx12 = std::wcscmp(argv[2], L"dx12") == 0;
    const bool on12 = std::wcscmp(argv[2], L"on12") == 0;
    const auto pmx = std::filesystem::absolute(argv[1]);
    auto app = std::make_unique<MMDApp>();
    PresentTrace presentTrace;
    bool initialized = false;
    int status = 1;
    try {
        Check(*ui_metrics::Output(), "MMS_UI_METRICS is required for a live scene-draw count");
        g_Block = app.get();
        std::memset(&app->state, 0, sizeof(app->state));
        app->InitDefaults();
        if (on12) plugins::SelectMmeRenderBackend(true);
        initialized = InitMainWindowAndD3D(app.get(), GetModuleHandleW(nullptr), SW_HIDE);
        Check(initialized, "initialize real editor and D3D device");
        if (!dx12) presentTrace.Install(on12);
        if (on12) CheckOn12Device(*app);
        const HWND window = app->MainWindow();
        UINT showFlags = SWP_SHOWWINDOW | SWP_NOACTIVATE;
        if (background) {
            Check(!IsWindowVisible(window), "background editor must initialize hidden");
            SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
            Check((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0, "set background editor no-activate style");
            showFlags |= SWP_NOOWNERZORDER | SWP_FRAMECHANGED;
        } else showFlags |= SWP_NOZORDER;
        Check(SetWindowPos(window, background ? HWND_BOTTOM : nullptr, 16, 16, 1120, 760, showFlags) &&
            IsWindowVisible(window) && !IsIconic(window), "show the editor without activation");
        if (background) std::puts("Verified main window: initially hidden, WS_EX_NOACTIVATE, shown at HWND_BOTTOM");
        LoadModelFile(app.get(), pmx.c_str(), false);
        Check(app->SelectedModel() != nullptr, "load the blue PMX triangle");
        EnableD3D12Native(dx12);
        std::ofstream samples(pmx.parent_path() / "samples.tsv");
        samples << "before-live";
        WriteTransfers(samples, *app);
        Check(updates::Initialize(app.get()), "start normal viewport scheduler");
        LiveBackground(*app, false);
        // Ensure the application actually uses the requested renderer.
        const HWND native = VisibleChild(app->MainWindow(), viewport_presentation_windows::kNativeScene);
        Check(dx12 == bool(native), "active presentation backend matches requested mode");
        Check(SceneCount() > 0, "scene counter observed real rendering");
        Capture(*app, "cal-white", samples, Background::White);
        LiveBackground(*app, true); Capture(*app, "cal-black", samples, Background::Black);
        LiveBackground(*app, false); Capture(*app, "cal-white-again", samples, Background::White);
        Gesture(*app, samples, "sidebar-escape", Grip::Sidebar, Ending::Escape);
        Gesture(*app, samples, "sidebar-capture", Grip::Sidebar, Ending::CaptureLoss);
        Gesture(*app, samples, "sidebar-commit", Grip::Sidebar, Ending::Commit);
        Gesture(*app, samples, "bottom-cancel", Grip::Bottom, Ending::CancelMode);
        Gesture(*app, samples, "bottom-commit", Grip::Bottom, Ending::Commit);
        Gesture(*app, samples, "window-cancel", Grip::Window, Ending::CancelMode);
        Gesture(*app, samples, "window-commit", Grip::Window, Ending::Commit);
        Check(DestroyWindow(window) && !IsWindow(window), "destroy the private editor window");
        // PostQuitMessage is a low-priority virtual post. Other queued work
        // must drain before USER32 delivers it, just as in WinMain's loop.
        const auto quitDeadline = GetTickCount64() + 3000;
        unsigned drained = 0;
        MSG last{};
        while (GetTickCount64() < quitDeadline) {
            MSG next{};
            if (!PeekMessageW(&next, nullptr, 0, 0, PM_REMOVE)) {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
                continue;
            }
            last = next;
            if (last.message == WM_QUIT) break;
            ++drained;
            TranslateMessage(&next); DispatchMessageW(&next);
        }
        std::printf("destroyed editor: drained=%u lastMsg=%04X quit=%d wParam=%llu\n", drained, last.message,
            int(last.message == WM_QUIT), static_cast<unsigned long long>(last.wParam));
        Check(last.message == WM_QUIT && !last.wParam, "editor window destruction must post its ordinary successful quit message");
        status = 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
    }
    if (initialized) {
        if (IsWindow(app->MainWindow())) DestroyWindow(app->MainWindow());
        ShutdownCleanup(app.get());
    }
    app.reset();
    g_Block = nullptr;
    if (!status) std::puts("PASS viewport resize input, scene history, first live frames and orderly window shutdown");
    return status;
}
