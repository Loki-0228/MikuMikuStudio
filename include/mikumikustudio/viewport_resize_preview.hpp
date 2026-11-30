#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace mikumikustudio {
class MMDApp;
namespace viewport_resize_preview {
// Editor-only geometry feedback; exports keep their independent frame clock.
bool Refresh(MMDApp*) noexcept;
bool Frozen(MMDApp*) noexcept;
RECT Target(MMDApp*) noexcept;
bool Paint(MMDApp*, HWND, HDC) noexcept;
void ObserveSizeMove(MMDApp*, bool) noexcept;
void BeforeLiveFrame(MMDApp*) noexcept;
void Presented(MMDApp*, bool) noexcept;
void Reset(MMDApp*) noexcept;
}
}
