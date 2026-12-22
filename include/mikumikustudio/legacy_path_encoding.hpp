#pragma once

#include <Windows.h>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mikumikustudio::legacy_path_encoding {

enum class TaggedPath { Unmarked, Valid, Invalid };

namespace detail {
inline bool Tagged(std::string_view value) noexcept {
    return value.size() >= 3 && std::memcmp(value.data(), "\xEF\xBB\xBF", 3) == 0;
}
inline bool EncodeExact(const wchar_t* source, UINT codePage, std::string& output) {
    const DWORD flags = codePage == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    BOOL replaced = FALSE;
    BOOL* replacement = codePage == CP_UTF8 ? nullptr : &replaced;
    const int needed = WideCharToMultiByte(codePage, flags, source, -1, nullptr, 0, nullptr, replacement);
    if (!needed || replaced) return false;
    std::string encoded(static_cast<std::size_t>(needed), '\0');
    if (!WideCharToMultiByte(codePage, flags, source, -1, encoded.data(), needed, nullptr, replacement) || replaced)
        return false;
    encoded.resize(encoded.size() - 1);
    const int decodedSize = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, encoded.c_str(), -1, nullptr, 0);
    if (!decodedSize) return false;
    std::wstring decoded(static_cast<std::size_t>(decodedSize), L'\0');
    if (!MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, encoded.c_str(), -1, decoded.data(), decodedSize))
        return false;
    decoded.resize(decoded.size() - 1);
    if (decoded != source) return false;
    output.swap(encoded);
    return true;
}
} // namespace detail

// Only the complete BOM opts into this encoding. Invalid tagged input must
// never be retried as an ANSI spelling. The output changes only on success.
inline TaggedPath DecodeTagged(std::string_view value, std::wstring& output) {
    if (!detail::Tagged(value)) return TaggedPath::Unmarked;
    value.remove_prefix(3);
    if (value.empty() || value.find('\0') != std::string_view::npos ||
        value.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        return TaggedPath::Invalid;
    const auto bytes = static_cast<int>(value.size());
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), bytes, nullptr, 0);
    if (!needed) return TaggedPath::Invalid;
    std::wstring decoded(static_cast<std::size_t>(needed), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), bytes, decoded.data(), needed))
        return TaggedPath::Invalid;
    output.swap(decoded);
    return TaggedPath::Valid;
}

// Capacity includes the terminating NUL, which is not stored in output.
// This codec performs no path lookup or filename substitution.
inline bool Encode(const wchar_t* source, std::size_t capacity, std::string& output) {
    if (!source || !capacity) return false;
    std::string encoded;
    if (detail::EncodeExact(source, GetACP(), encoded) && !detail::Tagged(encoded)) {
        if (encoded.size() >= capacity) return false;
        output.swap(encoded);
        return true;
    }
    if (!detail::EncodeExact(source, CP_UTF8, encoded)) return false;
    encoded.insert(0, "\xEF\xBB\xBF", 3);
    if (encoded.size() >= capacity) return false;
    output.swap(encoded);
    return true;
}

namespace detail {
struct DirectoryPathProvider {
    DWORD Short(const wchar_t* source, wchar_t* output, DWORD capacity) const {
        return ::GetShortPathNameW(source, output, capacity);
    }
    DWORD Long(const wchar_t* source, wchar_t* output, DWORD capacity) const {
        return ::GetLongPathNameW(source, output, capacity);
    }
};
template<class Read> bool ReadDirectorySpelling(Read&& read, std::wstring& output) {
    const DWORD required = read(nullptr, 0);
    // Win32 directory spellings have a bounded UTF-16 representation. Refuse
    // provider overflow or an insufficient buffer instead of truncating or retrying.
    if (!required || required > 32768) return false;
    std::vector<wchar_t> buffer(required, wchar_t(0xFFFF));
    const DWORD count = read(buffer.data(), required);
    if (!count || count >= required || buffer[count] || std::wmemchr(buffer.data(), L'\0', count)) return false;
    std::wstring owned(buffer.data(), count);
    output.swap(owned); return true;
}
template<class Provider> bool ShortDirectoryWithProvider(const std::wstring& parent, std::wstring& result,
                                                        Provider& provider) {
    std::wstring shortened, expandedShort, expandedOriginal;
    if (!ReadDirectorySpelling([&](wchar_t* out, DWORD count) { return provider.Short(parent.c_str(), out, count); }, shortened) ||
        !std::filesystem::path(shortened).is_absolute()) return false;
    if (!ReadDirectorySpelling([&](wchar_t* out, DWORD count) { return provider.Long(shortened.c_str(), out, count); }, expandedShort) ||
        !ReadDirectorySpelling([&](wchar_t* out, DWORD count) { return provider.Long(parent.c_str(), out, count); }, expandedOriginal) ||
        !std::filesystem::path(expandedShort).is_absolute() || !std::filesystem::path(expandedOriginal).is_absolute() ||
        CompareStringOrdinal(expandedShort.c_str(), int(expandedShort.size()),
            expandedOriginal.c_str(), int(expandedOriginal.size()), TRUE) != CSTR_EQUAL) return false;
    result.swap(shortened);
    return true;
}

// Injectable directory queries keep error and capacity checks deterministic
// without depending on a test volume's optional 8.3 naming configuration.
template<class Provider> bool ProjectFilenameWithProvider(const wchar_t* source, std::size_t capacity,
    std::string& output, std::wstring* spelling, Provider& provider, DWORD* failure = nullptr) noexcept {
    struct RestoreError {
        DWORD saved = GetLastError();
        ~RestoreError() { SetLastError(saved); }
    } restore;
    if (failure) *failure = ERROR_INVALID_NAME;
    try {
        std::string encoded;
        std::wstring projected;
        if (Encode(source, capacity, encoded)) {
            if (spelling) projected.assign(source);
        } else {
            if (!source || !capacity) return false;
            const std::filesystem::path original(source);
            if (!original.is_absolute()) return false;
            const auto parent = original.parent_path().native();
            const auto leaf = original.filename().native();
            if (parent.empty() || leaf.empty() || leaf == L"." || leaf == L"..") return false;
            if (!ShortDirectoryWithProvider(parent, projected, provider)) return false;
            if (projected.back() != L'\\' && projected.back() != L'/') projected.push_back(L'\\');
            // Concatenate the original leaf literally; never pass it through
            // GetShortPathNameW or permit path::operator/ to reinterpret it.
            projected.append(leaf);
            if (!Encode(projected.c_str(), capacity, encoded)) return false;
        }
        // Both allocations and all filesystem validation precede publication.
        output.swap(encoded);
        if (spelling) spelling->swap(projected);
        if (failure) *failure = ERROR_SUCCESS;
        return true;
    } catch (const std::bad_alloc&) {
        if (failure) *failure = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    } catch (...) { return false; }
}
} // namespace detail

// Resolve the parent only. A provider may return the original spelling on
// volumes without short names. Callers decide whether it is useful.
inline bool ShortDirectory(const std::wstring& parent, std::wstring& result) {
    detail::DirectoryPathProvider provider;
    return detail::ShortDirectoryWithProvider(parent, result, provider);
}

// Private legacy transport for providers with verifiable 8.3 parent names.
// The original basename is retained so derived .fx/.emd names still identify
// that leaf. This is not a general long-path or all-filesystem compatibility
// guarantee. Both outputs and LastError are unchanged on failure.
// The optional failure status is an independent diagnostic output, not text
// publication: success, invalid name, or an allocation failure caught here.
inline bool ProjectFilename(const wchar_t* source, std::size_t capacity, std::string& output,
                            std::wstring* spelling = nullptr, DWORD* failure = nullptr) noexcept {
    detail::DirectoryPathProvider provider;
    return detail::ProjectFilenameWithProvider(source, capacity, output, spelling, provider, failure);
}

} // namespace mikumikustudio::legacy_path_encoding
