#pragma once

#include <windows.h>

namespace mikumikustudio::isolated_test_desktop {
inline constexpr wchar_t childOption[] = L"--test-desktop=";
inline bool active = false;

// The launcher returns its child's exit code. Only the verified GUI process
// continues past WinMain's argument handling.
struct Startup {
    bool runHere;
    DWORD exitCode;
};
Startup Start(const wchar_t* expected, int argc, wchar_t** argv);
}
