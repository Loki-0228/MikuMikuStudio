#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace mikumikustudio {
class MMDApp;
namespace rotation_edit {
constexpr unsigned kInputCommand = 32819;
constexpr unsigned kInterpolationCommand = 32820;
bool QuaternionInput();
void SetInputForTest(bool enabled);
bool Normalize(float* quaternion);
bool CommitComponent(MMDApp*, HWND edit);
bool ResetComponent(MMDApp*, int component);
void ConfigureDialog(HWND, MMDApp*);
void RefreshMenu(MMDApp*);
bool HandleCommand(MMDApp*, unsigned command);
}
}
