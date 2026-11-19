#include "../on12_output.hpp"
#include <d3d9on12.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#pragma push_macro("NTDDI_VERSION")
#pragma push_macro("_WIN32_WINNT")
#undef NTDDI_VERSION
#undef _WIN32_WINNT
#define NTDDI_VERSION NTDDI_WINBLUE
#define _WIN32_WINNT _WIN32_WINNT_WINBLUE
#include <dcomp.h>
#pragma pop_macro("_WIN32_WINNT")
#pragma pop_macro("NTDDI_VERSION")
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <iostream>
#include <stdexcept>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace mme_re::mmhack;
namespace {
void check(HRESULT hr, const char* operation) {
  if (FAILED(hr)) {
    std::cerr << operation << " hr=0x" << std::hex << unsigned(hr) << '\n';
    throw std::runtime_error(operation);
  }
}
struct Window {
  HWND value = CreateWindowExW(0, L"STATIC", L"On12 output test", WS_POPUP,
      0, 0, 160, 160, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  ~Window() { if (value) DestroyWindow(value); }
};
struct CompositionOutput {
  ComPtr<IDCompositionDesktopDevice> device;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual2> visual;
  ComPtr<IDXGISwapChain1> chain;
  unsigned attached = 0;
  unsigned detached = 0;
} composition;

HRESULT __cdecl mount(const void*, HWND parent, const RECT* destination, IUnknown* content) noexcept {
  if (!content) {
    auto result = composition.visual ? composition.visual->SetContent(nullptr) : S_OK;
    if (SUCCEEDED(result) && composition.target) result = composition.target->SetRoot(nullptr);
    if (SUCCEEDED(result) && composition.device) result = composition.device->Commit();
    composition.visual.Reset();
    composition.target.Reset();
    composition.device.Reset();
    composition.chain.Reset();
    if (SUCCEEDED(result)) ++composition.detached;
    return result;
  }
  ComPtr<IDXGISwapChain1> chain;
  auto result = content->QueryInterface(IID_PPV_ARGS(&chain));
  if (FAILED(result)) return result;
  DXGI_SWAP_CHAIN_DESC1 desc{};
  result = chain->GetDesc1(&desc);
  if (FAILED(result)) return result;
  if (!destination || desc.Width != UINT(destination->right - destination->left) ||
      desc.Height != UINT(destination->bottom - destination->top) ||
      desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) return E_FAIL;
  HWND window = nullptr;
  if (SUCCEEDED(chain->GetHwnd(&window)) && window) return E_FAIL;
  if (!composition.chain) {
    const auto library = LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto create = library ? reinterpret_cast<decltype(&DCompositionCreateDevice2)>(
        GetProcAddress(library, "DCompositionCreateDevice2")) : nullptr;
    if (!create) return E_NOTIMPL;
    result = create(nullptr, IID_PPV_ARGS(&composition.device));
    if (SUCCEEDED(result)) result = composition.device->CreateTargetForHwnd(parent, FALSE, &composition.target);
    if (SUCCEEDED(result)) result = composition.device->CreateVisual(&composition.visual);
    if (SUCCEEDED(result)) result = composition.visual->SetContent(chain.Get());
    if (SUCCEEDED(result)) result = composition.target->SetRoot(composition.visual.Get());
    if (SUCCEEDED(result)) result = composition.device->Commit();
    if (FAILED(result)) return result;
  }
  composition.chain = chain;
  ++composition.attached;
  return S_OK;
}

void checkComposition(IDirect3DDevice9* device, HWND window) {
  const RECT destination{12, 24, 76, 88};
  auto begin = [&] {
    auto output = CreateOn12Output();
    output->SetInteractive(true);
    output->SetComposition(mount, window, destination);
    IDirect3DSurface9* surface = nullptr;
    check(output->AcquireSurface(device, 64, 64, D3DFMT_A8R8G8B8, &surface), "acquire the first color surface");
    check(device->ColorFill(surface, nullptr, 0xff000000), "fill the first color surface");
    if (output->Present(device, surface, nullptr) != D3DERR_WASSTILLDRAWING || composition.attached)
      throw std::runtime_error("First Present did not defer windowless output preparation");
    return output;
  };
  // Retiring an output during preparation must leave the UI unbound and
  // let a replacement prepare and publish its own compositor content.
  begin().reset();
  auto output = begin();
  for (const DWORD color : {0xff126ac9ul, 0xffd94621ul}) {
    const auto deadline = GetTickCount64() + 5000;
    HRESULT result;
    do {
      IDirect3DSurface9* surface = nullptr;
      result = output->AcquireSurface(device, 64, 64, D3DFMT_A8R8G8B8, &surface);
      if (SUCCEEDED(result)) {
        check(device->ColorFill(surface, nullptr, color), "fill composed color surface");
        result = output->Present(device, surface, nullptr);
      }
      if (result == D3DERR_WASSTILLDRAWING) Sleep(1);
    } while (result == D3DERR_WASSTILLDRAWING && GetTickCount64() < deadline);
    check(result, "present windowless composition chain");
  }
  if (composition.attached < 2 || !composition.chain)
    throw std::runtime_error("Composition chain was not published during Present");
  output.reset();
  if (composition.detached != 1 || composition.chain)
    throw std::runtime_error("Composition chain was not detached during retirement");
}
}
int main() {
  try {
    // Enable validation when Graphics Tools is installed, before any D3D device.
    const auto d3d12 = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using GetDebug = HRESULT(WINAPI*)(REFIID, void**);
    const auto debug = d3d12 ? reinterpret_cast<GetDebug>(GetProcAddress(d3d12, "D3D12GetDebugInterface")) : nullptr;
    ComPtr<ID3D12Debug> validation;
    if (debug && SUCCEEDED(debug(IID_PPV_ARGS(&validation)))) validation->EnableDebugLayer();
    const auto d3d9 = LoadLibraryExW(L"d3d9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto create = d3d9 ? reinterpret_cast<PFN_Direct3DCreate9On12>(GetProcAddress(d3d9, "Direct3DCreate9On12")) : nullptr;
    if (!create) { std::cout << "SKIP: D3D9On12 unavailable\n"; return 77; }
    D3D9ON12_ARGS args{}; args.Enable9On12 = TRUE;
    ComPtr<IDirect3D9> factory; factory.Attach(create(D3D_SDK_VERSION, &args, 1));
    if (!factory) { std::cout << "SKIP: no On12 adapter\n"; return 77; }
    Window parent, child;
    if (!parent.value || !child.value) throw std::runtime_error("Window creation");
    SetWindowLongPtrW(child.value, GWL_STYLE, WS_CHILD | WS_DISABLED);
    SetParent(child.value, parent.value);
    D3DPRESENT_PARAMETERS params{};
    params.hDeviceWindow = parent.value; params.Windowed = TRUE;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.BackBufferWidth = params.BackBufferHeight = 160;
    params.BackBufferFormat = D3DFMT_A8R8G8B8;
    ComPtr<IDirect3DDevice9> device;
    check(factory->CreateDevice(0, D3DDEVTYPE_HAL, parent.value,
        D3DCREATE_HARDWARE_VERTEXPROCESSING, &params, &device), "Create On12 device");
    ComPtr<IDirect3DDevice9On12> interop;
    check(device.As(&interop), "Confirm actual On12 backend");
    ComPtr<ID3D12Device> native;
    check(interop->GetD3D12Device(IID_PPV_ARGS(&native)), "Get D3D12 device");
    ComPtr<ID3D12InfoQueue> messages;
    if (validation) check(native.As(&messages), "Get D3D12 validation messages");
    if (messages) messages->ClearStoredMessages();
    checkComposition(device.Get(), parent.value);
    check(device->Reset(&params), "Reset after detaching the composed output");
    std::cout << "PASS: real On12 background preparation, windowless output, retirement and Reset\n" << std::flush;
    for (unsigned generation = 0; generation != 3; ++generation) {
      const UINT size = 64 + generation * 16;
      ComPtr<IDirect3DSurface9> readback;
      check(device->CreateOffscreenPlainSurface(size, size, D3DFMT_A8R8G8B8,
          D3DPOOL_SYSTEMMEM, &readback, nullptr), "Create readback");
      auto output = CreateOn12Output();
      output->SetInteractive(generation == 1);
      IDirect3DSurface9* staging = nullptr;
      DWORD previousColor = 0;
      for (unsigned frame = 0; frame != 12; ++frame) {
        IDirect3DSurface9* surface = nullptr;
        HRESULT acquired;
        const auto deadline = GetTickCount64() + 5000;
        do {
          acquired = output->AcquireSurface(device.Get(), size, size, D3DFMT_A8R8G8B8, &surface);
          if (acquired == D3DERR_WASSTILLDRAWING) Sleep(1);
        } while (acquired == D3DERR_WASSTILLDRAWING && GetTickCount64() < deadline);
        check(acquired, "Acquire presentation slot");
        if (staging) {
          if (staging != surface) throw std::runtime_error("The On12 interop surface was not reused");
          check(device->GetRenderTargetData(surface, readback.Get()), "D3D9 read after native return");
          D3DLOCKED_RECT pixels{};
          check(readback->LockRect(&pixels, nullptr, D3DLOCK_READONLY), "Read pixels");
          const auto actual = *static_cast<const DWORD*>(pixels.pBits);
          check(readback->UnlockRect(), "Unlock pixels");
          if (actual != previousColor)
            throw std::runtime_error("Stale/corrupted shared surface after native copy");
        }
        staging = surface;
        const DWORD color = 0xff126ac9 + 0x901 * frame;
        previousColor = color;
        check(device->ColorFill(surface, nullptr, color), "D3D9 update after native use");
        const auto presented = output->Present(device.Get(), surface, child.value);
        if (generation != 1 || presented != D3DERR_WASSTILLDRAWING)
          check(presented, "DXGI presentation");
      }
      output.reset(); readback.Reset();
      check(device->Reset(&params), "Reset after releasing DXGI output");
    }
    if (messages) {
      for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0; messages->GetMessage(i, nullptr, &size);
        std::vector<char> bytes(size);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
        check(messages->GetMessage(i, message, &size), "Read validation message");
        if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) {
          std::cerr << message->pDescription << '\n';
          throw std::runtime_error("D3D12 validation error");
        }
      }
    }
    std::cout << "PASS: real On12/DXGI interop, 36 changing frames, three output lifecycles and Reset; validation="
        << (validation ? "enabled" : "unavailable") << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n'; return 1;
  }
}
