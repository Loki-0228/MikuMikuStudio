#include "on12_output.hpp"
#include <d3d9on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <new>

namespace mme_re::mmhack {
namespace {
using Microsoft::WRL::ComPtr;

HRESULT CompositionFailure(HRESULT result) noexcept {
  return result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET ||
      result == E_OUTOFMEMORY ? result : E_NOTIMPL;
}

struct NativeOutput {
  struct Frame {
    ComPtr<ID3D12Resource> buffer;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    UINT64 finished = 0;
  };
  ComPtr<IDXGISwapChain3> swap;
  ComPtr<ID3D12Fence> fence;
  std::array<Frame, 2> frames;
  HANDLE event = nullptr;

  ~NativeOutput() { if (event) CloseHandle(event); }

  HRESULT Initialize(ID3D12Device* device, ID3D12CommandQueue* queue,
                     const D3D12_RESOURCE_DESC& resource, HWND window, bool composed) noexcept {
    // Resolve DXGI only for On12; ordinary DX9 keeps its older OS requirements.
    const auto dxgi = GetModuleHandleW(L"dxgi.dll");
    using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
    const auto create = dxgi ? reinterpret_cast<CreateFactory>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    if (!create) return E_NOINTERFACE;
    ComPtr<IDXGIFactory2> factory;
    auto hr = create(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = UINT(resource.Width); desc.Height = resource.Height;
    desc.Format = resource.Format; desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = UINT(frames.size());
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> first;
    if (composed) {
      desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
      desc.Scaling = DXGI_SCALING_STRETCH;
      desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
      hr = factory->CreateSwapChainForComposition(queue, &desc, nullptr, &first);
      if (FAILED(hr)) return CompositionFailure(hr);
    } else {
      hr = factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &first);
      if (FAILED(hr)) return hr;
      hr = factory->MakeWindowAssociation(window, DXGI_MWA_NO_WINDOW_CHANGES);
      if (FAILED(hr)) return hr;
    }
    hr = first.As(&swap);
    if (FAILED(hr)) return hr;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) return hr;
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return HRESULT_FROM_WIN32(GetLastError());
    for (UINT i = 0; i < frames.size(); ++i) {
      auto& frame = frames[i];
      hr = swap->GetBuffer(i, IID_PPV_ARGS(&frame.buffer));
      if (FAILED(hr)) return hr;
      hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator));
      if (FAILED(hr)) return hr;
      hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frame.allocator.Get(), nullptr, IID_PPV_ARGS(&frame.commands));
      if (FAILED(hr)) return hr;
      hr = frame.commands->Close();
      if (FAILED(hr)) return hr;
    }
    return S_OK;
  }
};

struct CompositionPreparation {
  std::unique_ptr<NativeOutput> output = std::make_unique<NativeOutput>();
  std::atomic<bool> ready{false};
  std::atomic<bool> abandoned{false};
  HRESULT result = E_FAIL;
};

struct CompositionWork {
  std::shared_ptr<CompositionPreparation> preparation;
  ComPtr<ID3D12Device> device;
  ComPtr<ID3D12CommandQueue> queue;
  D3D12_RESOURCE_DESC description{};
  HMODULE module = nullptr;

  static void CALLBACK Run(PTP_CALLBACK_INSTANCE instance, void* context) noexcept {
    std::unique_ptr<CompositionWork> work(static_cast<CompositionWork*>(context));
    // Retirement can abandon this work while it still owns native resources.
    FreeLibraryWhenCallbackReturns(instance, work->module);
    auto& preparation = *work->preparation;
    if (preparation.abandoned.load(std::memory_order_relaxed)) return;
    preparation.result = preparation.output->Initialize(work->device.Get(), work->queue.Get(),
                                                        work->description, nullptr, true);
    preparation.ready.store(true, std::memory_order_release);
  }
};

class Output final : public On12Output {
  ComPtr<IDirect3DSurface9> staging_;
  ComPtr<ID3D12Device> device_;
  ComPtr<ID3D12CommandQueue> queue_;
  std::unique_ptr<NativeOutput> native_;
  std::shared_ptr<CompositionPreparation> preparing_;
  UINT64 serial_ = 0;
  struct Lease {
    ComPtr<IDirect3DDevice9On12> interop;
    ComPtr<IDirect3DSurface9> surface;
    ComPtr<ID3D12Resource> resource;
    UINT64 until = 0;
  } lease_;

  HRESULT Wait(UINT64 value, bool nonblocking = false) {
    if (!value) return S_OK;
    auto* fence = native_->fence.Get();
    const auto completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
    if (completed >= value) return S_OK;
    if (nonblocking) return D3DERR_WASSTILLDRAWING;
    const auto hr = fence->SetEventOnCompletion(value, native_->event);
    if (FAILED(hr)) return hr;
    if (WaitForSingleObject(native_->event, INFINITE) != WAIT_OBJECT_0) return E_FAIL;
    return fence->GetCompletedValue() == UINT64_MAX ? DXGI_ERROR_DEVICE_REMOVED : S_OK;
  }
  HRESULT ReturnSurface() {
    if (!lease_.surface) return S_OK;
    ID3D12Fence* fences[] = {native_ ? native_->fence.Get() : nullptr};
    const auto result = lease_.interop->ReturnUnderlyingResource(lease_.surface.Get(), lease_.until ? 1 : 0,
        lease_.until ? &lease_.until : nullptr, lease_.until ? fences : nullptr);
    if (SUCCEEDED(result)) lease_ = {};
    return result;
  }

  HRESULT EnsureNative(const D3D12_RESOURCE_DESC& description, HWND window) noexcept {
    if (native_) return S_OK;
    if (preparing_) {
      if (!preparing_->ready.load(std::memory_order_acquire)) return D3DERR_WASSTILLDRAWING;
      const auto result = preparing_->result;
      if (SUCCEEDED(result)) native_ = std::move(preparing_->output);
      preparing_.reset();
      return result;
    }
    try {
      if (Composed() && Interactive()) {
        // The worker receives a texture description and D3D12 objects. The
        // borrowed D3D9 surface and compositor binding stay on the caller.
        auto preparation = std::make_shared<CompositionPreparation>();
        auto work = std::make_unique<CompositionWork>();
        work->preparation = preparation;
        work->device = device_;
        work->queue = queue_;
        work->description = description;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&CompositionWork::Run), &work->module)) {
          auto* submitted = work.release();
          if (TrySubmitThreadpoolCallback(CompositionWork::Run, submitted, nullptr)) {
            preparing_ = std::move(preparation);
            return D3DERR_WASSTILLDRAWING;
          }
          work.reset(submitted);
          FreeLibrary(work->module);
        }
      }
      auto output = std::make_unique<NativeOutput>();
      const auto result = output->Initialize(device_.Get(), queue_.Get(), description, window, Composed());
      if (SUCCEEDED(result)) native_ = std::move(output);
      return result;
    } catch (const std::bad_alloc&) {
      return E_OUTOFMEMORY;
    }
  }
public:
  ~Output() override {
    if (preparing_) preparing_->abandoned.store(true, std::memory_order_relaxed);
    if (Composed() && native_) BindComposition(nullptr);
    if (native_) {
      auto* fence = native_->fence.Get();
      const auto value = ++serial_;
      if (SUCCEEDED(queue_->Signal(fence, value))) {
        if (SUCCEEDED(Wait(value)) || fence->GetCompletedValue() == UINT64_MAX) ReturnSurface();
      } else if (fence->GetCompletedValue() == UINT64_MAX) {
        ReturnSurface();
      }
    } else ReturnSurface();
  }
  HRESULT AcquireSurface(IDirect3DDevice9* device, UINT width, UINT height, D3DFORMAT format,
                         IDirect3DSurface9** surface) override {
    *surface = nullptr;
    if (preparing_ && !preparing_->ready.load(std::memory_order_acquire))
      return D3DERR_WASSTILLDRAWING;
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
      if (!native_) {
        const auto initialized = EnsureNative(source->GetDesc(), window);
        if (FAILED(initialized)) return initialized;
      }
      auto& frame = native_->frames[native_->swap->GetCurrentBackBufferIndex()];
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
      result = queue_->Signal(native_->fence.Get(), value);
      if (FAILED(result)) return result;
      lease_.until = frame.finished = value;
      return S_OK;
    };
    hr = copy();
    if (!submitted) {
      const auto returned = ReturnSurface();
      return FAILED(returned) ? returned : hr;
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
      const auto attached = BindComposition(native_->swap.Get());
      if (FAILED(attached)) return CompositionFailure(attached);
    }
    return native_->swap->Present(0, Interactive() ? DXGI_PRESENT_DO_NOT_WAIT : 0);
  }
};
}
std::unique_ptr<On12Output> CreateOn12Output() { return std::make_unique<Output>(); }
}
