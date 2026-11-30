#pragma once
#include <Windows.h>

namespace mikumikustudio::viewport_resize_layers {
RECT Fit(const RECT& source, const RECT& frame) noexcept;
bool Freeze(HWND parent, const RECT& frame) noexcept;
bool Resize(HWND parent, const RECT& frame) noexcept;
void Restore(HWND parent, const RECT& frame) noexcept;
void Commit() noexcept;
void Clear() noexcept;
}
