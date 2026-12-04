#pragma once

#include "../../include/mikumikustudio/legacy_path_encoding.hpp"
#include "../../include/mikumikustudio/pmm_paths.hpp"
#include "../render/legacy_mme_assignment_text.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mme_re::mmhack::saved_path_projection {
namespace fs = std::filesystem;
constexpr std::size_t MaxBytes = 16 * 1024 * 1024;
struct Error final : std::exception {
    HRESULT result;
    explicit Error(HRESULT value) noexcept : result(value) {}
    const char* what() const noexcept override { return "saved EMM path projection failed"; }
};
inline void Require(bool condition, HRESULT result = E_INVALIDARG) { if (!condition) throw Error{result}; }
inline HRESULT FileError() { const auto code = GetLastError(); return HRESULT_FROM_WIN32(code ? code : ERROR_READ_FAULT); }
inline void Check(BOOL success) { if (!success) throw Error{FileError()}; }
inline bool Equal(std::wstring_view a, std::wstring_view b) {
    return a.size() <= INT_MAX && b.size() <= INT_MAX &&
        CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}
inline bool ValidWide(std::wstring_view text) {
    return text.find(L'\0') == text.npos && text.size() <= INT_MAX &&
        (text.empty() || WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr));
}
inline std::wstring Decode(std::string_view value, bool utf8 = false) {
    std::wstring decoded;
    const auto tag = mikumikustudio::legacy_path_encoding::DecodeTagged(value, decoded);
    Require(tag != mikumikustudio::legacy_path_encoding::TaggedPath::Invalid);
    if (tag == mikumikustudio::legacy_path_encoding::TaggedPath::Valid) return decoded;
    Require(!value.empty() && value.find('\0') == value.npos && value.size() <= INT_MAX);
    const auto cp = utf8 ? CP_UTF8 : GetACP();
    const auto count = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), nullptr, 0);
    Require(count > 0);
    decoded.resize(std::size_t(count));
    Require(MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), decoded.data(), count) == count);
    return decoded;
}
inline std::wstring_view DecodeFilename(const std::string& value, std::array<wchar_t, 256>& output) {
    Require(!value.empty() && value.size() < 256 && value.find('\0') == value.npos);
    std::string_view bytes(value);
    const bool tagged = bytes.size() >= 3 && std::memcmp(bytes.data(), "\xef\xbb\xbf", 3) == 0;
    if (tagged) bytes.remove_prefix(3);
    Require(!bytes.empty());
    const auto count = MultiByteToWideChar(tagged ? CP_UTF8 : GetACP(), MB_ERR_INVALID_CHARS,
        bytes.data(), int(bytes.size()), output.data(), int(output.size()));
    Require(count > 0);
    return {output.data(), std::size_t(count)};
}
inline fs::path Absolute(std::wstring_view value) {
    Require(ValidWide(value));
    auto path = fs::path(value).lexically_normal().make_preferred();
    Require(path.is_absolute());
    return path;
}
inline std::wstring FileSpelling(const fs::path& path) {
    auto text = path.native();
    if (text.rfind(L"\\\\?\\", 0) == 0) return text;
    if (text.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + text.substr(2);
    return L"\\\\?\\" + text;
}
struct ObjectPath { std::wstring projected, canonical; };
struct ParentPath { std::wstring projected, canonical; };
struct Paths {
    std::vector<ObjectPath> objects;
    std::vector<ParentPath> parents;
    std::size_t bytes = 0;
};
inline void Add(Paths& paths, std::wstring_view projectedValue, std::wstring_view canonicalValue) {
    const auto projected = Absolute(projectedValue), canonical = Absolute(canonicalValue);
    Require(projected.filename().native() == canonical.filename().native());
    const auto& p = projected.native(); const auto& c = canonical.native();
    for (const auto& entry : paths.objects) {
        if (!Equal(entry.projected, p)) continue;
        Require(Equal(entry.canonical, c));
        return;
    }
    Require(paths.objects.size() < 65536);
    const auto bytes = (p.size() + c.size()) * sizeof(wchar_t) + sizeof(ObjectPath);
    Require(bytes <= MaxBytes && paths.bytes <= MaxBytes - bytes, E_OUTOFMEMORY);
    if (!Equal(p, c)) {
        const auto shortParent = projected.parent_path().native(), longParent = canonical.parent_path().native();
        std::vector<wchar_t> expanded(32768), shortened(32768);
        auto count = GetLongPathNameW(shortParent.c_str(), expanded.data(), DWORD(expanded.size()));
        Require(count && count < expanded.size() && Equal(Absolute({expanded.data(), count}).native(), longParent));
        count = GetShortPathNameW(longParent.c_str(), shortened.data(), DWORD(shortened.size()));
        Require(count && count < shortened.size() && Equal(Absolute({shortened.data(), count}).native(), shortParent));
        bool found = false;
        for (const auto& parent : paths.parents) if (Equal(parent.projected, shortParent)) {
            Require(Equal(parent.canonical, longParent)); found = true;
        }
        if (!found) {
            const auto parentBytes = (shortParent.size() + longParent.size()) * sizeof(wchar_t) + sizeof(ParentPath);
            Require(parentBytes <= MaxBytes - bytes && paths.bytes <= MaxBytes - bytes - parentBytes, E_OUTOFMEMORY);
            paths.parents.push_back({shortParent, longParent});
            paths.bytes += parentBytes;
        }
    }
    paths.objects.push_back({p, c});
    paths.bytes += bytes;
}
inline std::optional<std::wstring> Object(const Paths& paths, std::wstring_view value) {
    const auto path = Absolute(value).native();
    std::optional<std::wstring> result;
    for (const auto& object : paths.objects) {
        if (!Equal(path, object.projected) && !Equal(path, object.canonical)) continue;
        Require(!result || Equal(*result, object.canonical));
        result = object.canonical;
    }
    Require(result.has_value());
    if (Equal(path, *result)) return std::nullopt;
    return result;
}
inline std::optional<std::wstring> Effect(const Paths& paths, std::wstring_view value) {
    const auto path = Absolute(value).native();
    std::optional<std::wstring> result;
    for (const auto& parent : paths.parents) {
        if (path.size() <= parent.projected.size() || !Equal(std::wstring_view(path).substr(0, parent.projected.size()), parent.projected)) continue;
        const auto next = path[parent.projected.size()];
        if (next != L'\\' && next != L'/') continue;
        const auto candidate = (fs::path(parent.canonical) / path.substr(parent.projected.size() + 1)).lexically_normal().native();
        Require(!result || Equal(*result, candidate));
        result = candidate;
    }
    return result;
}
inline std::string Encode(std::wstring_view value, bool utf8, bool tagged) {
    Require(ValidWide(value));
    std::wstring owned(value);
    std::string encoded;
    if (utf8 || tagged) {
        Require(mikumikustudio::legacy_path_encoding::detail::EncodeExact(owned.c_str(), CP_UTF8, encoded));
        if (tagged) encoded.insert(0, "\xef\xbb\xbf", 3);
    } else Require(mikumikustudio::legacy_path_encoding::Encode(owned.c_str(), MaxBytes, encoded));
    return encoded;
}
template<class Char>
std::basic_string<Char> RewriteText(std::basic_string_view<Char> text, const Paths& paths, bool utf8 = false) {
    namespace detail = mikumikustudio::native_mesh::legacy_mme_assignment_text::detail;
    Require(text.size() <= MaxBytes / sizeof(Char));
    std::basic_string<Char> result;
    result.reserve(text.size());
    const auto append = [&](std::basic_string_view<Char> chunk) {
        const auto limit = MaxBytes / sizeof(Char);
        Require(chunk.size() <= limit && result.size() <= limit - chunk.size(), E_OUTOFMEMORY);
        result.append(chunk);
    };
    std::size_t cursor = 0;
    bool objectSection = false, effectSection = false, sawObject = false, sawEffect = false;
    std::vector<std::basic_string<Char>> objectKeys;
    for (std::size_t offset = 0; offset < text.size();) {
        const auto line = detail::ReadLine(text, offset);
        const auto trimmed = detail::Trim(offset ? line.text : detail::WithoutBom(line.text));
        if (!trimmed.empty() && trimmed.front() == '[') {
            Require(trimmed.size() >= 2 && trimmed.back() == ']');
            const auto name = detail::Trim(trimmed.substr(1, trimmed.size() - 2));
            objectSection = detail::Equal(name, std::string_view("Object"));
            effectSection = detail::Equal(name, std::string_view("Effect")) ||
                (name.size() > 7 && detail::Equal(name.substr(0, 7), std::string_view("Effect@")));
            if (objectSection) { Require(!sawObject); sawObject = true; }
            if (detail::Equal(name, std::string_view("Effect"))) { Require(!sawEffect); sawEffect = true; }
        } else if (objectSection || effectSection) {
            const auto equals = line.text.find('=');
            if (equals != line.text.npos) {
                const auto key = detail::Trim(line.text.substr(0, equals));
                bool pathRow = detail::ObjectKey(key);
                if (effectSection && !pathRow) {
                    const auto bracket = key.find('[');
                    pathRow = detail::Equal(key, std::string_view("Default")) ||
                        (bracket != key.npos && detail::ObjectKey(key.substr(0, bracket)) &&
                        key.back() == ']' && detail::Digits(key.substr(bracket + 1, key.size() - bracket - 2)));
                }
                if (pathRow) {
                    if (objectSection) {
                        for (const auto& previous : objectKeys) Require(!detail::Equal(std::basic_string_view<Char>(previous), key));
                        objectKeys.emplace_back(key);
                    }
                    const auto raw = line.text.substr(equals + 1), left = detail::TrimStart(raw);
                    auto value = detail::TrimEnd(left);
                    std::size_t quote = 0;
                    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                        quote = 1; value = value.substr(1, value.size() - 2);
                    }
                    const bool keyword = detail::Equal(value, std::string_view("none")) ||
                        detail::Equal(value, std::string_view("hide")) || detail::Equal(value, std::string_view("default")) ||
                        detail::Equal(value, std::string_view("main_default"));
                    if (!keyword || objectSection) {
                        std::wstring decoded;
                        bool tagged = false;
                        if constexpr (sizeof(Char) == 1) {
                            tagged = value.size() >= 3 && std::memcmp(value.data(), "\xef\xbb\xbf", 3) == 0;
                            decoded = Decode(value, utf8);
                        } else { decoded.assign(value); Require(ValidWide(decoded)); }
                        std::optional<std::wstring> replacement;
                        if (objectSection) replacement = Object(paths, decoded);
                        else if (fs::path(decoded).is_absolute()) replacement = Effect(paths, decoded);
                        if (replacement) {
                            const auto begin = offset + equals + 1 + raw.size() - left.size() + quote;
                            append(text.substr(cursor, begin - cursor));
                            if constexpr (sizeof(Char) == 1) append(Encode(*replacement, utf8, tagged));
                            else append(*replacement);
                            cursor = begin + value.size();
                        }
                    }
                }
            }
        }
        offset = line.next;
    }
    Require(sawObject);
    append(text.substr(cursor));
    Require(result.size() <= MaxBytes / sizeof(Char));
    return result;
}
inline std::string Rewrite(const std::string& bytes, const Paths& paths) {
    Require(!bytes.empty() && bytes.size() <= MaxBytes);
    const auto first = static_cast<unsigned char>(bytes[0]);
    const auto second = bytes.size() > 1 ? static_cast<unsigned char>(bytes[1]) : 0;
    if ((first == 0xff && second == 0xfe) || (first == 0xfe && second == 0xff)) {
        Require(bytes.size() % 2 == 0);
        const bool little = first == 0xff;
        std::wstring wide(bytes.size() / 2, L'\0');
        for (std::size_t i = 0; i < wide.size(); ++i) {
            const auto a = static_cast<unsigned char>(bytes[2 * i]), b = static_cast<unsigned char>(bytes[2 * i + 1]);
            wide[i] = wchar_t(little ? a | (b << 8) : b | (a << 8));
        }
        Require(ValidWide(wide));
        const auto rewritten = RewriteText<wchar_t>(wide, paths);
        std::string result(rewritten.size() * 2, '\0');
        for (std::size_t i = 0; i < rewritten.size(); ++i) {
            const auto code = static_cast<unsigned>(rewritten[i]);
            result[2 * i + (little ? 0 : 1)] = char(code & 0xff);
            result[2 * i + (little ? 1 : 0)] = char(code >> 8);
        }
        return result;
    }
    const bool utf8 = bytes.size() >= 3 && std::memcmp(bytes.data(), "\xef\xbb\xbf", 3) == 0;
    if (utf8) Require(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0) > 0);
    return RewriteText<char>(bytes, paths, utf8);
}
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
struct FileStamp {
    bool exists = false;
    BY_HANDLE_FILE_INFORMATION info{};
};
inline FileStamp Stamp(const fs::path& path) {
    Handle file{CreateFileW(FileSpelling(path).c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (file.value == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
        throw Error{HRESULT_FROM_WIN32(error)};
    }
    FileStamp result; result.exists = true;
    Check(GetFileInformationByHandle(file.value, &result.info));
    Require(!(result.info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)));
    return result;
}
inline bool Same(const FileStamp& a, const FileStamp& b) {
    return a.exists == b.exists && (!a.exists || (a.info.dwVolumeSerialNumber == b.info.dwVolumeSerialNumber &&
        a.info.nFileIndexHigh == b.info.nFileIndexHigh && a.info.nFileIndexLow == b.info.nFileIndexLow &&
        a.info.nFileSizeHigh == b.info.nFileSizeHigh && a.info.nFileSizeLow == b.info.nFileSizeLow &&
        a.info.ftLastWriteTime.dwHighDateTime == b.info.ftLastWriteTime.dwHighDateTime &&
        a.info.ftLastWriteTime.dwLowDateTime == b.info.ftLastWriteTime.dwLowDateTime));
}
struct ConsumedSave {
    fs::path emm;
    Paths paths;
    FileStamp before;
};
struct FileCalls {
    decltype(&::ReplaceFileW) replace = &::ReplaceFileW;
    decltype(&::CopyFileW) copy = &::CopyFileW;
};
inline void RecoveryLog(const char* message, DWORD error, const std::wstring& target,
                        const std::wstring& temporary, const std::wstring& backup) noexcept {
    char detail[192]{};
    std::snprintf(detail, sizeof(detail), "MMDFacade: %s (Win32=%lu); recovery files retained\n", message,
        static_cast<unsigned long>(error));
    OutputDebugStringA(detail);
    OutputDebugStringW(L"  target: "); OutputDebugStringW(target.c_str()); OutputDebugStringW(L"\n");
    OutputDebugStringW(L"  canonical candidate: "); OutputDebugStringW(temporary.c_str()); OutputDebugStringW(L"\n");
    OutputDebugStringW(L"  original backup: "); OutputDebugStringW(backup.c_str()); OutputDebugStringW(L"\n");
}
inline void RecoverMissingTarget(const FileStamp& original, const FileCalls& calls,
                                 const std::wstring& target, const std::wstring& temporary,
                                 const std::wstring& backup) noexcept {
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    const auto missing = GetLastError();
    if (missing != ERROR_FILE_NOT_FOUND && missing != ERROR_PATH_NOT_FOUND) return;
    // Keep the verified backup's identity locked while CopyFile opens it by
    // name. Recovery creates a missing destination; it never replaces one.
    Handle retained{CreateFileW(backup.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (retained.value == INVALID_HANDLE_VALUE) {
        RecoveryLog("cannot open original backup", GetLastError(), target, temporary, backup); return;
    }
    FileStamp current; current.exists = true;
    if (!GetFileInformationByHandle(retained.value, &current.info)) {
        RecoveryLog("cannot verify original backup", GetLastError(), target, temporary, backup); return;
    }
    if ((current.info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || !Same(current, original)) {
        RecoveryLog("original backup identity changed; restoration refused", ERROR_FILE_INVALID, target, temporary, backup); return;
    }
    try {
        if (!calls.copy(backup.c_str(), target.c_str(), TRUE)) {
            RecoveryLog("restoring missing target failed", GetLastError(), target, temporary, backup); return;
        }
        RecoveryLog("restored original target; canonical publication still failed", 0, target, temporary, backup);
    } catch (...) {
        RecoveryLog("restoring missing target threw", ERROR_UNHANDLED_EXCEPTION, target, temporary, backup);
    }
}
inline HRESULT Complete(const ConsumedSave& saved, const FileCalls& calls = {}) {
    Require(calls.replace && calls.copy);
    const auto after = Stamp(saved.emm);
    if (Same(saved.before, after)) return S_FALSE;
    Require(after.exists, HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    const auto targetSpelling = FileSpelling(saved.emm);
    Handle input{CreateFileW(targetSpelling.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (input.value == INVALID_HANDLE_VALUE) throw Error{FileError()};
    FileStamp opened; opened.exists = true;
    Check(GetFileInformationByHandle(input.value, &opened.info));
    Require(Same(after, opened), HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
    Require(!after.info.nFileSizeHigh && after.info.nFileSizeLow && after.info.nFileSizeLow <= MaxBytes);
    std::string bytes(after.info.nFileSizeLow, '\0'); DWORD read = 0;
    Check(ReadFile(input.value, bytes.data(), DWORD(bytes.size()), &read, nullptr));
    Require(read == bytes.size(), HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));
    const auto rewritten = Rewrite(bytes, saved.paths);
    if (rewritten == bytes) return S_OK;
    static volatile LONG64 sequence = 0;
    fs::path temporary;
    std::wstring temporarySpelling;
    Handle output;
    for (unsigned retry = 0; retry < 64; ++retry) {
        const auto next = InterlockedIncrement64(&sequence);
        Require(next > 0, E_OUTOFMEMORY);
        temporary = saved.emm.parent_path() / (L".mms-path-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(next) + L".tmp");
        temporarySpelling = FileSpelling(temporary);
        output.value = CreateFileW(temporarySpelling.c_str(), GENERIC_WRITE, FILE_SHARE_DELETE, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (output.value != INVALID_HANDLE_VALUE) break;
        Require(GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ALREADY_EXISTS, FileError());
    }
    Require(output.value != INVALID_HANDLE_VALUE, E_FAIL);
    struct Cleanup {
        const std::wstring& file;
        bool remove = true;
        ~Cleanup() { if (remove) DeleteFileW(file.c_str()); }
    } cleanup{temporarySpelling};
    DWORD written = 0;
    Check(WriteFile(output.value, rewritten.data(), DWORD(rewritten.size()), &written, nullptr));
    Require(written == rewritten.size(), HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
    Check(FlushFileBuffers(output.value));
    Check(CloseHandle(output.value)); output.value = INVALID_HANDLE_VALUE;
    std::wstring backupSpelling;
    Handle reserved;
    for (unsigned retry = 0; retry < 64; ++retry) {
        const auto next = InterlockedIncrement64(&sequence);
        Require(next > 0, E_OUTOFMEMORY);
        const auto backup = saved.emm.parent_path() / (L".mms-path-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(next) + L".bak");
        backupSpelling = FileSpelling(backup);
        reserved.value = CreateFileW(backupSpelling.c_str(), GENERIC_WRITE, FILE_SHARE_DELETE, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (reserved.value != INVALID_HANDLE_VALUE) break;
        const auto error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) throw Error{HRESULT_FROM_WIN32(error)};
    }
    Require(reserved.value != INVALID_HANDLE_VALUE, E_FAIL);
    Cleanup backupCleanup{backupSpelling};
    Check(CloseHandle(reserved.value)); reserved.value = INVALID_HANDLE_VALUE;
    Require(Same(after, Stamp(saved.emm)), HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
    // ReplaceFile can fail after renaming the original. From this point the
    // operating system owns the naming transition: never delete either copy,
    // even when the original error or subsequent restoration reports failure.
    cleanup.remove = false;
    backupCleanup.remove = false;
    if (!calls.replace(targetSpelling.c_str(), temporarySpelling.c_str(), backupSpelling.c_str(), 0, nullptr, nullptr)) {
        const auto error = GetLastError();
        RecoveryLog("ReplaceFile failed", error, targetSpelling, temporarySpelling, backupSpelling);
        RecoverMissingTarget(after, calls, targetSpelling, temporarySpelling, backupSpelling);
        throw Error{HRESULT_FROM_WIN32(error ? error : ERROR_WRITE_FAULT)};
    }
    RecoveryLog("canonical EMM published; retained undo backup", 0, targetSpelling, temporarySpelling, backupSpelling);
    return S_OK;
}
} // namespace mme_re::mmhack::saved_path_projection
