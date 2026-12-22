#pragma once
#include "mikumikustudio/model.hpp"
#include <Windows.h>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace mikumikustudio {
// Indexed toon overrides use a fixed CP932 field, including PMX models.
// A full PMD field need not have a trailing NUL.
inline bool ModelToonTablePath(const mdl::ModelRecord& model, int index, wchar_t (&path)[512]) noexcept {
    if (index < 0 || index >= static_cast<int>(std::size(model.pmdToonFileNames))) return false;
    const auto& name = model.pmdToonFileNames[index];
    const auto length = strnlen_s(name, std::size(name));
    const auto directory = wcsnlen_s(model.modelDirectory, std::size(model.modelDirectory));
    if (!length || directory == std::size(model.modelDirectory)) return false;
    const int written = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, name, static_cast<int>(length),
        path + directory, static_cast<int>(std::size(path) - directory - 1));
    if (!written) return false;
    std::memcpy(path, model.modelDirectory, directory * sizeof(wchar_t));
    path[directory + written] = L'\0';
    return true;
}
} // namespace mikumikustudio
