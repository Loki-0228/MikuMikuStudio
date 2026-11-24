#pragma once
#include <Windows.h>
#include <filesystem>
#include <string_view>

namespace mikumikustudio {
class MMDApp;
namespace shortcut_settings {
void Show(MMDApp *, HWND owner);
void Transfer(MMDApp *, HWND owner, bool importing);
void Reload();
bool ValidSection(std::string_view json);
bool TransferFile(const std::filesystem::path &path, bool importing);
bool Handle(MMDApp *, const MSG &);
}
}
