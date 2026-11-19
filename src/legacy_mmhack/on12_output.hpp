#pragma once
#include <d3d9.h>
#include <memory>
#include "../../sdk/mms/include/mms/legacy_viewport.h"

namespace mme_re::mmhack {
class On12Output {
public:
  virtual ~On12Output() = default;
  void SetInteractive(bool interactive) noexcept { interactive_ = interactive; }
  void SetComposition(MmsLegacyViewportCompositionFnV1 bind, HWND window, const RECT& destination) noexcept {
    composition_ = bind;
    window_ = window;
    destination_ = destination;
  }
  // The returned surface is borrowed until Present or destruction. Acquire
  // again after presenting to obtain a surface safe for D3D9 writes.
  // An interactive acquire returns D3DERR_WASSTILLDRAWING while the copy is busy.
  virtual HRESULT AcquireSurface(IDirect3DDevice9* device, UINT width, UINT height,
                                 D3DFORMAT format, IDirect3DSurface9** surface) = 0;
  virtual HRESULT Present(IDirect3DDevice9* device, IDirect3DSurface9* surface, HWND window) = 0;
protected:
  bool Interactive() const noexcept { return interactive_; }
  bool Composed() const noexcept { return composition_ != nullptr; }
  HRESULT BindComposition(IUnknown* content) const noexcept {
    return composition_(this, window_, content ? &destination_ : nullptr, content);
  }
private:
  bool interactive_ = false;
  MmsLegacyViewportCompositionFnV1 composition_ = nullptr;
  HWND window_ = nullptr;
  RECT destination_{};
};
std::unique_ptr<On12Output> CreateOn12Output();
}
