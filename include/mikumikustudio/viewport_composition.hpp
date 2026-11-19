#pragma once
#include <windows.h>
#include <unknwn.h>

namespace mikumikustudio::viewport_composition {
HRESULT Set(const void* owner, HWND window, const RECT* destination, IUnknown* content) noexcept;
void Hide() noexcept;
void HideStale(HWND window, const RECT& viewport) noexcept;
}
