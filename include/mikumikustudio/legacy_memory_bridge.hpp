#pragma once
#include <Windows.h>
namespace mikumikustudio {
class MMDApp;
namespace legacy_memory {
bool HandleMessage(MMDApp&, HWND, UINT, WPARAM, LPARAM, LRESULT&) noexcept;
}
}
