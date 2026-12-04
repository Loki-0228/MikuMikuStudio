#pragma once

#include "mikumikustudio/text_encoding.hpp"
#include "project_relocation.hpp"
#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string_view>
#include <vector>

namespace mikumikustudio::pmm_path_encoding {

inline bool SameSpelling(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size() || left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        return false;
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

namespace detail {
struct VolumePath {
    std::filesystem::path normalized;
    std::wstring volume;
};

inline bool NormalizeWithinVolume(const std::filesystem::path& path, bool directory, VolumePath& result) {
    // The loader's parser treats a UNC server/share as one indivisible
    // volume and rejects traversal above it before any normalization.
    project_relocation::detail::FilePath parsed;
    const auto input = directory ? path / L"__mms_resource_anchor__" : path;
    if (!project_relocation::detail::Parse(input.native(), parsed)) return false;
    if (directory) parsed.parts.pop_back();
    auto normalized = parsed.Prefix(parsed.parts.size());
    if (parsed.parts.empty()) normalized += L'\\';
    result.normalized = std::filesystem::path(std::move(normalized));
    result.volume = std::move(parsed.volume);
    return true;
}
} // namespace detail

// Only model/accessory loaders consume this explicit project-relative form.
// The caller freezes an absolute save directory once for the whole snapshot.
// Failure leaves the destination intact; allocation failures reach the save's
// existing exception boundary instead of becoming a path-capacity refusal.
inline bool EncodeResource(char* destination, std::size_t capacity, std::wstring_view source,
                           const std::filesystem::path& projectDirectory) {
    if (!destination || !capacity || source.find(L'\0') != source.npos) return false;
    const std::wstring owned(source);
    std::vector<char> staged(capacity);
    if (text_encoding::EncodeProjectPath(staged.data(), staged.size(), owned.c_str())) {
        std::memcpy(destination, staged.data(), staged.size());
        return true;
    }

    const std::filesystem::path original(owned);
    if (!original.is_absolute() || !projectDirectory.is_absolute() ||
        original.filename().empty() || projectDirectory.native().find(L'\0') != std::wstring::npos)
        return false;
    std::string validated;
    if (!text_encoding::EncodeExact(owned.c_str(), CP_UTF8, validated) ||
        !text_encoding::EncodeExact(projectDirectory.c_str(), CP_UTF8, validated)) return false;
    detail::VolumePath sourcePath, directoryPath, rejoined;
    if (!detail::NormalizeWithinVolume(original, false, sourcePath) ||
        !detail::NormalizeWithinVolume(projectDirectory, true, directoryPath) ||
        !SameSpelling(sourcePath.volume, directoryPath.volume)) return false;
    const auto& absolute = sourcePath.normalized;
    const auto& base = directoryPath.normalized;
    const auto relative = absolute.lexically_relative(base);
    if (relative.empty() || relative == L"." || relative.has_root_path() ||
        !detail::NormalizeWithinVolume(base / relative, false, rejoined) ||
        !SameSpelling(rejoined.volume, sourcePath.volume) ||
        !SameSpelling(rejoined.normalized.native(), absolute.native())) return false;
    std::string bytes;
    if (!text_encoding::EncodeExact(relative.c_str(), CP_UTF8, bytes) ||
        capacity <= 3 || bytes.size() >= capacity - 3) return false;
    std::fill(staged.begin(), staged.end(), '\0');
    std::memcpy(staged.data(), "\xEF\xBB\xBF", 3);
    std::memcpy(staged.data() + 3, bytes.data(), bytes.size());
    std::memcpy(destination, staged.data(), staged.size());
    return true;
}

} // namespace mikumikustudio::pmm_path_encoding
