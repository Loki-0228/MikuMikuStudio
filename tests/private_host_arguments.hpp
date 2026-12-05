#pragma once

#include "mikumikustudio/isolated_test_desktop.hpp"
#include <string_view>

// The caller supplies one fixture DLL path and optionally an inherited private desktop.
inline bool VerifyHostFixtureDesktop(int argc, wchar_t** argv) {
    if (argc == 2) return true;
    using namespace mikumikustudio::isolated_test_desktop;
    constexpr std::wstring_view prefix = childOption;
    if (argc != 4 || std::wstring_view(argv[2]) != L"--test-ui=isolated" ||
        std::wstring_view(argv[3]).substr(0, prefix.size()) != prefix) return false;
    return Start(argv[3] + prefix.size(), 0, nullptr).runHere;
}
