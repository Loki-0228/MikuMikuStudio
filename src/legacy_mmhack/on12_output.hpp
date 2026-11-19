#pragma once
#include <d3d9.h>
#include <memory>

namespace mme_re::mmhack {
class On12Output {
public:
  virtual ~On12Output() = default;
  void SetInteractive(bool interactive) noexcept { interactive_ = interactive; }
  // Before reusing a DX9 surface, release any lease held by the output copy.
  // An interactive call may report a busy queue before the surface is written.
  virtual HRESULT PrepareForCopy() { return S_OK; }
  virtual HRESULT Present(IDirect3DDevice9* device, IDirect3DSurface9* surface, HWND window) = 0;
protected:
  bool Interactive() const noexcept { return interactive_; }
private:
  bool interactive_ = false;
};
std::unique_ptr<On12Output> CreateOn12Output();
}
