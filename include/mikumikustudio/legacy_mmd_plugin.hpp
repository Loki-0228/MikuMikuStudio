#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d9.h>
#include <string>

namespace mikumikustudio {
class MMDApp;

namespace legacy_mmd_plugin {
void Start(MMDApp* app) noexcept;
void Stop() noexcept;
// After the user accepts closing, keep the window/device alive while a foreign
// Effect call finishes. Completion closes the already-approved window once.
bool StopForClose(HWND window) noexcept;
bool ClosePending() noexcept;
// ABI1 receives Reset; ABI2+ also receives PostReset with the real result.
HRESULT ResetDevice(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) noexcept;
// These host entry points dispatch inherited callbacks for each loaded object.
HRESULT BeginScene(IDirect3DDevice9*) noexcept;
HRESULT BeginFrameScene(IDirect3DDevice9*, D3DCOLOR clearColor) noexcept;
HRESULT EndScene(IDirect3DDevice9*) noexcept;
HRESULT Clear(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD) noexcept;
HRESULT Present(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*) noexcept;
// Editor viewport output. A busy swap chain may decline the frame.
HRESULT PresentEditorViewport(IDirect3DDevice9*, const RECT& viewport, HWND, MMDApp* app = nullptr) noexcept;
HRESULT DrawIndexedPrimitive(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT base, UINT minimum,
    UINT vertices, UINT start, UINT count) noexcept;
bool RecordIndexedMaterial(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT base, UINT minimum,
    UINT vertices, UINT start, UINT count, HRESULT&, const float* edgeColor = nullptr) noexcept;
}
}
