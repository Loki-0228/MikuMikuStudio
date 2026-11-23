#pragma once
#include <filesystem>
#include <string>

namespace mikumikustudio::win32_file_path {
// Use at Unicode file API boundaries for an already-known absolute path.
// Keep the ordinary spelling for paths stored in project and package state.
inline std::wstring Extended(const std::filesystem::path& path) {
    if (!path.is_absolute()) return path.native();
    auto name = path.lexically_normal().make_preferred().native();
    if (name.compare(0, 4, L"\\\\?\\") == 0 || name.compare(0, 4, L"\\\\.\\") == 0)
        return name;
    if (name.compare(0, 2, L"\\\\") == 0) return L"\\\\?\\UNC\\" + name.substr(2);
    return L"\\\\?\\" + name;
}

inline std::filesystem::path Ordinary(std::wstring name) {
    if (name.compare(0, 8, L"\\\\?\\UNC\\") == 0)
        return L"\\\\" + name.substr(8);
    if (name.size() >= 7 && name.compare(0, 4, L"\\\\?\\") == 0 &&
        ((name[4] >= L'A' && name[4] <= L'Z') || (name[4] >= L'a' && name[4] <= L'z')) &&
        name[5] == L':' && name[6] == L'\\')
        return name.substr(4);
    return name;
}
}
