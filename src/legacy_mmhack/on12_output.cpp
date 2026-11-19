#include "on12_output.hpp"
#include <d3d9on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>

namespace mme_re::mmhack {
namespace {
using Microsoft::WRL::ComPtr;
class Output final : public On12Output {
  ComPtr<IDirect3DSurface9> staging_;
  ComPtr<ID3D12Device> device_;
  ComPtr<ID3D12CommandQueue> queue_;
  ComPtr<IDXGISwapChain3> swap_;
  ComPtr<ID3D12Fence> fence_;
  struct Frame {
    ComPtr<ID3D12Resource> buffer;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    UINT64 finished = 0;
  };
  std::array<Frame, 2> frames_;
  UINT64 serial_ = 0;
  HANDLE event_ = nullptr;
  struct Lease {
    ComPtr<IDirect3DDevice9On12> interop;
    ComPtr<IDirect3DSurface9> surface;
    ComPtr<ID3D12Resource> resource;
    UINT64 until = 0;
  } lease_;

  HRESULT Wait(UINT64 value, bool nonblocking = false) {
    if (!value) return S_OK;
    const auto completed = fence_->GetCompletedValue();
    if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
    if (completed >= value) return S_OK;
    if (nonblocking) return D3DERR_WASSTILLDRAWING;
    const auto hr = fence_->SetEventOnCompletion(value, event_);
    if (FAILED(hr)) return hr;
    if (WaitForSingleObject(event_, INFINITE) != WAIT_OBJECT_0) return E_FAIL;
    return fence_->GetCompletedValue() == UINT64_MAX ? DXGI_ERROR_DEVICE_REMOVED : S_OK;
  }
  HRESULT ReturnSurface() {
    if (!lease_.surface) return S_OK;
    ID3D12Fence* fences[] = {fence_.Get()};
    const auto result = lease_.interop->ReturnUnderlyingResource(lease_.surface.Get(), lease_.until ? 1 : 0,
        lease_.until ? &lease_.until : nullptr, lease_.until ? fences : nullptr);
    if (SUCCEEDED(result)) lease_ = {};
    return result;
  }
  HRESULT InitializeSwap(ID3D12Resource* source, HWND window) {
    // Resolve DXGI only for On12; ordinary DX9 keeps its older OS requirements.
    const auto dxgi = GetModuleHandleW(L"dxgi.dll");
    using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = dxgi ? reinterpret_cast<CreateFactory>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    if (!create) return E_NOINTERFACE;
    ComPtr<IDXGIFactory2> factory;
    auto hr = create(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;
    const auto resource = source->GetDesc();
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = UINT(resource.Width); desc.Height = resource.Height;
    desc.Format = resource.Format; desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = UINT(frames_.size());
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> first;
    if (Composed()) {
      desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
      desc.Scaling = DXGI_SCALING_STRETCH;
      desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
      hr = factory->CreateSwapChainForComposition(queue_.Get(), &desc, nullptr, &first);
      if (FAILED(hr)) return CompositionFailure(hr);
    } else {
      hr = factory->CreateSwapChainForHwnd(queue_.Get(), window, &desc, nullptr, nullptr, &first);
      if (FAILED(hr)) return hr;
      hr = factory->MakeWindowAssociation(window, DXGI_MWA_NO_WINDOW_CHANGES);
      if (FAILED(hr)) return hr;
    }
    hr = first.As(&swap_);
    if (FAILED(hr)) return hr;
    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr)) return hr;
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event_) return HRESULT_FROM_WIN32(GetLastError());
    for (UINT i = 0; i < frames_.size(); ++i) {
      auto& frame = frames_[i];
      hr = swap_->GetBuffer(i, IID_PPV_ARGS(&frame.buffer));
      if (FAILED(hr)) return hr;
      hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator));
      if (FAILED(hr)) return hr;
      hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frame.allocator.Get(), nullptr, IID_PPV_ARGS(&frame.commands));
      if (FAILED(hr)) return hr;
      hr = frame.commands->Close();
      if (FAILED(hr)) return hr;
    }
    return S_OK;
  }
public:
  ~Output() override {
    if (Composed() && swap_) BindComposition(nullptr);
    if (queue_ && fence_ && event_) {
      const auto value = ++serial_;
      if (SUCCEEDED(queue_->Signal(fence_.Get(), value))) {
        if (SUCCEEDED(Wait(value)) || fence_->GetCompletedValue() == UINT64_MAX) ReturnSurface();
      } else if (fence_->GetCompletedValue() == UINT64_MAX) {
        ReturnSurface();
      }
    }
    if (event_) CloseHandle(event_);
  }
  HRESULT AcquireSurface(IDirect3DDevice9* device, UINT width, UINT height, D3DFORMAT format,
                         IDirect3DSurface9** surface) override {
    *surface = nullptr;
    auto result = PrepareForCopy();
    if (FAILED(result)) return result;
    // Reuse a stable DX9 interop surface for this output. DXGI rotates its
    // own back buffers separately.
    if (!staging_) {
      result = device->CreateRenderTarget(width, height, format, D3DMULTISAMPLE_NONE, 0, FALSE, &staging_, nullptr);
      if (FAILED(result)) return result;
    }
    *surface = staging_.Get();
    return S_OK;
  }
  HRESULT Present(IDirect3DDevice9* device, IDirect3DSurface9* surface, HWND window) override {
    const auto hr = Publish(device, surface, window);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return D3DERR_WASSTILLDRAWING;
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ? D3DERR_DEVICELOST : hr;
  }
private:
  HRESULT PrepareForCopy() {
    if (!lease_.surface) return S_OK;
    if (!lease_.until) return D3DERR_DEVICELOST;
    const auto result = Wait(lease_.until, Interactive());
    if (result == DXGI_ERROR_DEVICE_REMOVED) return D3DERR_DEVICELOST;
    if (FAILED(result)) return result;
    return ReturnSurface();
  }
  static HRESULT CompositionFailure(HRESULT result) noexcept {
    return result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET ||
        result == E_OUTOFMEMORY ? result : E_NOTIMPL;
  }
  HRESULT Publish(IDirect3DDevice9* device, IDirect3DSurface9* surface, HWND window) {
    if (lease_.surface) return D3DERR_WASSTILLDRAWING;
    ComPtr<IDirect3DDevice9On12> interop;
    auto hr = device->QueryInterface(IID_PPV_ARGS(&interop));
    if (FAILED(hr)) return hr;
    if (!queue_) {
      hr = interop->GetD3D12Device(IID_PPV_ARGS(&device_));
      if (FAILED(hr)) return hr;
      D3D12_COMMAND_QUEUE_DESC desc{};
      desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
      hr = device_->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue_));
      if (FAILED(hr)) return hr;
      queue_->SetName(L"MMHack viewport copy queue");
    }
    ComPtr<ID3D12Resource> source;
    hr = interop->UnwrapUnderlyingResource(surface, queue_.Get(), IID_PPV_ARGS(&source));
    if (FAILED(hr)) return hr;
    // Keep the checked-out surface while the native queue still reads it.
    lease_ = {interop, surface, source, 0};
    bool submitted = false;
    auto copy = [&]() -> HRESULT {
      if (!swap_) {
        const auto initialized = InitializeSwap(source.Get(), window);
        if (FAILED(initialized)) return initialized;
      }
      auto& frame = frames_[swap_->GetCurrentBackBufferIndex()];
      auto result = Wait(frame.finished, Interactive());
      if (FAILED(result)) return result;
      result = frame.allocator->Reset();
      if (FAILED(result)) return result;
      result = frame.commands->Reset(frame.allocator.Get(), nullptr);
      if (FAILED(result)) return result;
      D3D12_RESOURCE_BARRIER barriers[2]{};
      for (auto& barrier : barriers) {
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
      }
      barriers[0].Transition = {source.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE};
      barriers[1].Transition = {frame.buffer.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST};
      frame.commands->ResourceBarrier(2, barriers);
      frame.commands->CopyResource(frame.buffer.Get(), source.Get());
      for (auto& barrier : barriers) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
      frame.commands->ResourceBarrier(2, barriers);
      result = frame.commands->Close();
      if (FAILED(result)) return result;
      ID3D12CommandList* commands[] = {frame.commands.Get()};
      queue_->ExecuteCommandLists(1, commands);
      submitted = true;
      const auto value = ++serial_;
      result = queue_->Signal(fence_.Get(), value);
      if (FAILED(result)) return result;
      lease_.until = frame.finished = value;
      return S_OK;
    };
    hr = copy();
    if (!submitted) {
      const auto returned = ReturnSurface();
      return FAILED(hr) ? hr : returned;
    }
    if (FAILED(hr)) return hr;
    // A DX9 transition can start too early on some On12 versions if the
    // resource is returned with an incomplete fence. Keep the lease until
    // the next viewport copy, or drain it now for synchronous callers.
    if (!Interactive()) {
      hr = PrepareForCopy();
      if (FAILED(hr)) return hr;
    }
    if (Composed()) {
      const auto attached = BindComposition(swap_.Get());
      if (FAILED(attached)) return CompositionFailure(attached);
    }
    return swap_->Present(0, Interactive() ? DXGI_PRESENT_DO_NOT_WAIT : 0);
  }
};
}
std::unique_ptr<On12Output> CreateOn12Output() { return std::make_unique<Output>(); }
}
