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
bool HandleInput(HWND, UINT, WPARAM, LPARAM) noexcept;
// ABI1 receives Reset; ABI2+ also receives PostReset with the real result.
// Effekseer recreates resources only after a successful reset.
HRESULT ResetDevice(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters) noexcept;
// These host entry points dispatch inherited callbacks for each loaded object.
// Effekseer's material draw callback stays at the native post-MME draw observer.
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
// 0: ordinary model; 1: resolved Effekseer template; -1: explicit .efk error.
int ResolveEffekseerModel(const wchar_t* path, std::wstring& templatePath) noexcept;
const wchar_t* EffekseerFilename(const wchar_t* modelPath);
bool EffekseerContext() noexcept;
// The audited Effekseer profile submits D3D9 draws. Keep its viewport on that
// device while it is active; the native D3D12 path would skip its callbacks.
bool RequiresD3D9Rendering() noexcept;
}
}
