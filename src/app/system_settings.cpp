#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "settings_json.hpp"
#include "plugin_settings_merge.hpp"
#include <mms/settings.h>
#include <atomic>

namespace mikumikustudio::system_settings {
namespace {
using plugins::Json;
using settings_json::Serialize;
constexpr DWORD MaximumBytes = static_cast<DWORD>(plugin_settings_merge::detail::MaximumBytes);
constexpr const char* PluginSection = plugin_settings_merge::detail::Section;
constexpr size_t MaximumPluginBytes = plugin_settings_merge::detail::MaximumPluginBytes;
static_assert(MaximumPluginBytes == MMS_SETTINGS_MAX_JSON_BYTES);
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
struct Lock {
    Handle file;
    OVERLAPPED overlap{};
    bool held = false;
    ~Lock() { if (held) UnlockFileEx(file.value, 0, 1, 0, &overlap); }
    Result Acquire(const std::filesystem::path& path, bool wait = true) {
        file.value = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file.value == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ? Result::Busy : Result::Io;
        }
        const auto start = GetTickCount64();
        do {
            if (LockFileEx(file.value, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                0, 1, 0, &overlap)) { held = true; return Result::Ok; }
            const auto error = GetLastError();
            if (error != ERROR_LOCK_VIOLATION && error != ERROR_IO_PENDING) return Result::Io;
            if (!wait || GetTickCount64() - start >= 2000) return Result::Busy;
            Sleep(10);
        } while (true);
    }
};
bool ValidName(std::string_view name) {
    return !name.empty() && name.size() <= 128 && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '.' || c == '_' || c == '-';
    });
}
void Merge(Json& destination, const Json& update) {
    for (const auto& entry : update.object) {
        auto found = destination.object.find(entry.first);
        if (found != destination.object.end() && found->second.kind == Json::Object && entry.second.kind == Json::Object)
            Merge(found->second, entry.second);
        else destination.object[entry.first] = entry.second;
    }
}
Result Load(const std::filesystem::path& path, Json& root) {
    Handle file;
    file.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Result::Missing : Result::Io;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.value, &size)) return Result::Io;
    if (size.QuadPart < 0 || size.QuadPart > MaximumBytes) return Result::Invalid;
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size()) return Result::Io;
    try {
        root = Json::Parse(bytes, MaximumBytes);
        if (root.kind != Json::Object || root.At("schemaVersion").kind != Json::Number ||
            root.At("schemaVersion").text != "1" || root.At("sections").kind != Json::Object) return Result::Invalid;
        for (const auto& section : root.At("sections").object)
            if (section.second.kind != Json::Object) return Result::Invalid;
    } catch (const std::invalid_argument&) { return Result::Invalid; }
    return Result::Ok;
}
// A native same-volume rename transfers the staged file's security metadata.
// Refuse a replacement if default staging would discard relevant restrictions;
// do not stage settings bytes into a file with different permissions.
constexpr SECURITY_INFORMATION SettingsSecurity = OWNER_SECURITY_INFORMATION |
    GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;
bool SupportsPluginPublication(HANDLE file) noexcept {
    BY_HANDLE_FILE_INFORMATION info{};
    // EFS recipients cannot be inferred from the encrypted attribute. Do
    // not publish via a staging file that might use different EFS recipients.
    return GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_ENCRYPTED));
}
bool LoadSecurity(const std::filesystem::path& path, std::vector<BYTE>& descriptor) {
    Handle original;
    original.value = CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (original.value == INVALID_HANDLE_VALUE || !SupportsPluginPublication(original.value)) return false;
    DWORD needed = 0;
    if (GetKernelObjectSecurity(original.value, SettingsSecurity, nullptr, 0, &needed) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || !needed || needed > 256 * 1024) return false;
    descriptor.resize(needed);
    return GetKernelObjectSecurity(original.value, SettingsSecurity, descriptor.data(), needed, &needed) &&
        needed == descriptor.size();
}
bool MatchesSecurity(HANDLE file, const std::vector<BYTE>& descriptor, std::vector<BYTE>& scratch) noexcept {
    DWORD needed = 0;
    return GetKernelObjectSecurity(file, SettingsSecurity, scratch.data(), static_cast<DWORD>(scratch.size()), &needed) &&
        needed == scratch.size() && scratch == descriptor;
}
enum class Publication { HostSection, PluginObject };
Result Save(const std::filesystem::path& path, const std::string& bytes, bool exists,
    Publication publication = Publication::HostSection) {
    static std::atomic<unsigned long> serial{0};
    const bool plugin = publication == Publication::PluginObject;
    const bool verifySecurity = exists && plugin;
    std::vector<BYTE> original;
    if (verifySecurity && !LoadSecurity(path, original)) return Result::Io;
    std::vector<BYTE> securityScratch(original.size());
    std::filesystem::path temporary;
    Handle file;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        temporary = path;
        temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++serial);
        const DWORD access = GENERIC_WRITE | (plugin ? FILE_READ_ATTRIBUTES | READ_CONTROL : 0);
        file.value = CreateFileW(temporary.c_str(), access, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file.value != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) return Result::Io;
    }
    if (file.value == INVALID_HANDLE_VALUE) return Result::Io;
    DWORD written = 0;
    const bool ready = (!plugin || SupportsPluginPublication(file.value)) &&
        (!verifySecurity || MatchesSecurity(file.value, original, securityScratch)) &&
        WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
        written == bytes.size() && FlushFileBuffers(file.value);
    CloseHandle(file.value); file.value = INVALID_HANDLE_VALUE;
    bool saved = false;
    if (ready) {
        if (exists && publication == Publication::HostSection)
            saved = ReplaceFileW(path.c_str(), temporary.c_str(), nullptr, 0, nullptr, nullptr) != FALSE;
        else {
            // The plugin path publishes with a single same-directory rename.
            // ReplaceFileW without a backup may displace the old target even
            // when it reports failure. Do not allow a copy/delete fallback.
            const DWORD flags = MOVEFILE_WRITE_THROUGH | (exists ? MOVEFILE_REPLACE_EXISTING : 0);
            saved = MoveFileExW(temporary.c_str(), path.c_str(), flags) != FALSE;
        }
    }
    if (!saved) DeleteFileW(temporary.c_str());
    return saved ? Result::Ok : Result::Io;
}
}
Result Store::ReadSection(std::string_view name, std::string& output) const noexcept {
    return Read(name, output, true);
}
Result Store::TryReadSection(std::string_view name, std::string& output) const noexcept {
    return Read(name, output, false);
}
Result Store::Read(std::string_view name, std::string& output, bool wait) const noexcept {
    try {
        if (!ValidName(name) || path_.empty() || !path_.is_absolute()) return Result::Invalid;
        std::error_code error;
        if (!std::filesystem::exists(path_.parent_path(), error)) return error ? Result::Io : Result::Missing;
        Lock lock;
        const auto acquired = lock.Acquire(path_.wstring() + L".lock", wait);
        if (acquired != Result::Ok) return acquired;
        Json root;
        const auto loaded = Load(path_, root);
        if (loaded != Result::Ok) return loaded;
        const auto& sections = root.At("sections").object;
        const auto found = sections.find(std::string(name));
        if (found == sections.end()) return Result::Missing;
        auto serialized = Serialize(found->second);
        output.swap(serialized);
        return Result::Ok;
    } catch (...) { return Result::Io; }
}
Result Store::WriteSection(std::string_view name, std::string_view object) const noexcept {
    return Write(name, object, false, nullptr);
}
Result Store::WriteSections(std::string_view sectionsObject) const noexcept {
    return Write({}, sectionsObject, false, nullptr, true);
}
Result Store::CompareExchangeSection(std::string_view name, const std::string* expected,
    std::string_view object) const noexcept {
    return Write(name, object, true, expected);
}
Result Store::Write(std::string_view name, std::string_view object, bool compare,
    const std::string* expected, bool multiple) const noexcept {
    try {
        if ((!multiple && (!ValidName(name) || name == PluginSection)) || path_.empty() || !path_.is_absolute()) return Result::Invalid;
        Json update;
        try { update = Json::Parse(object, MaximumBytes); }
        catch (const std::invalid_argument&) { return Result::Invalid; }
        if (update.kind != Json::Object) return Result::Invalid;
        if (multiple) {
            if (update.object.empty()) return Result::Invalid;
            for (const auto& entry : update.object)
                if (!ValidName(entry.first) || entry.first == PluginSection || entry.second.kind != Json::Object) return Result::Invalid;
        }
        std::string expectedCanonical;
        if (compare && expected) {
            try {
                const auto parsed = Json::Parse(*expected, MaximumBytes);
                if (parsed.kind != Json::Object) return Result::Invalid;
                expectedCanonical = Serialize(parsed);
            } catch (const std::invalid_argument&) { return Result::Invalid; }
        }
        std::error_code error;
        std::filesystem::create_directories(path_.parent_path(), error);
        if (error) return Result::Io;
        Lock lock;
        const auto acquired = lock.Acquire(path_.wstring() + L".lock");
        if (acquired != Result::Ok) return acquired;
        Json root;
        const auto loaded = Load(path_, root);
        if (loaded != Result::Ok && loaded != Result::Missing) return loaded;
        std::string before;
        if (loaded == Result::Missing) root = Json::Parse("{\"schemaVersion\":1,\"sections\":{}}");
        else before = Serialize(root);
        auto& sections = root.object.at("sections").object;
        if (multiple) {
            for (const auto& entry : update.object) {
                auto& section = sections[entry.first];
                if (section.kind != Json::Object) section.kind = Json::Object;
                Merge(section, entry.second);
            }
        } else {
            const auto current = sections.find(std::string(name));
            if (compare && (expected ? current == sections.end() || Serialize(current->second) != expectedCanonical
                : current != sections.end())) return Result::Conflict;
            auto& section = sections[std::string(name)];
            if (section.kind != Json::Object) section.kind = Json::Object;
            if (compare) section = std::move(update);
            else Merge(section, update);
        }
        auto bytes = Serialize(root);
        if (bytes.size() > MaximumBytes) return Result::Invalid;
        // Validate combined depth/node limits as well as byte size before save.
        try { Json::Parse(bytes, MaximumBytes); }
        catch (const std::invalid_argument&) { return Result::Invalid; }
        if (bytes == before) return Result::Ok;
        bytes += '\n';
        if (bytes.size() > MaximumBytes) return Result::Invalid;
        return Save(path_, bytes, loaded == Result::Ok);
    } catch (...) { return Result::Io; }
}
namespace {
PluginResult FileStatus(Result result) noexcept {
    switch (result) {
    case Result::Ok: return PluginResult::Ok;
    case Result::Missing: return PluginResult::Missing;
    case Result::Invalid: return PluginResult::Corrupt;
    case Result::Busy: return PluginResult::Busy;
    default: return PluginResult::Io;
    }
}
}
PluginResult Store::ReadPlugin(std::string_view manifestId, std::string& output) const noexcept {
    try {
        if (!plugin_settings_merge::detail::RegularManifestId(manifestId) || !path_.is_absolute())
            return PluginResult::Invalid;
        std::error_code error;
        if (!std::filesystem::exists(path_.parent_path(), error)) return error ? PluginResult::Io : PluginResult::Missing;
        Lock lock;
        const auto acquired = lock.Acquire(path_.wstring() + L".lock", false);
        if (acquired != Result::Ok) return FileStatus(acquired);
        Json root;
        const auto loaded = Load(path_, root);
        if (loaded != Result::Ok) return FileStatus(loaded);
        const Json* entry = nullptr;
        if (plugin_settings_merge::Lookup(root, manifestId, entry) != plugin_settings_merge::Result::Ready)
            return PluginResult::Corrupt;
        if (!entry) return PluginResult::Missing;
        auto bytes = Serialize(*entry);
        if (bytes.size() > MaximumPluginBytes) return PluginResult::Limit;
        output.swap(bytes);
        return PluginResult::Ok;
    } catch (...) { return PluginResult::Io; }
}
PluginResult Store::CompareMergePlugin(std::string_view manifestId, std::string_view expected,
    std::string_view patch) const noexcept {
    try {
        if (!plugin_settings_merge::detail::RegularManifestId(manifestId) || !path_.is_absolute())
            return PluginResult::Invalid;
        Json baseline, update;
        try {
            if (!expected.empty()) baseline = Json::Parse(expected, MaximumPluginBytes);
            update = Json::Parse(patch, MaximumPluginBytes);
        } catch (const std::invalid_argument&) { return PluginResult::Invalid; }
        if ((!expected.empty() && baseline.kind != Json::Object) || update.kind != Json::Object)
            return PluginResult::Invalid;
        std::error_code error;
        std::filesystem::create_directories(path_.parent_path(), error);
        if (error) return PluginResult::Io;
        Lock lock;
        const auto acquired = lock.Acquire(path_.wstring() + L".lock", false);
        if (acquired != Result::Ok) return FileStatus(acquired);
        Json root;
        const auto loaded = Load(path_, root);
        if (loaded != Result::Ok && loaded != Result::Missing) return FileStatus(loaded);
        if (loaded == Result::Missing) root = Json::Parse("{\"schemaVersion\":1,\"sections\":{}}");
        std::string bytes;
        const auto result = plugin_settings_merge::Plan(root, manifestId,
            expected.empty() ? nullptr : &baseline, update,
            [](const Json& value) { return Serialize(value); }, bytes);
        switch (result) {
        case plugin_settings_merge::Result::Ready:
            return FileStatus(Save(path_, bytes, loaded == Result::Ok, Publication::PluginObject));
        case plugin_settings_merge::Result::Unchanged: return PluginResult::Ok;
        case plugin_settings_merge::Result::Conflict: return PluginResult::Conflict;
        case plugin_settings_merge::Result::Corrupt: return PluginResult::Corrupt;
        case plugin_settings_merge::Result::Invalid: return PluginResult::Invalid;
        case plugin_settings_merge::Result::Limit: return PluginResult::Limit;
        }
        return PluginResult::Io;
    } catch (...) { return PluginResult::Io; }
}

Result Store::Transfer(const std::filesystem::path& external, bool importing, ValidateSection validate) const noexcept {
    try {
        if (external.empty() || path_.empty() || !path_.is_absolute()) return Result::Invalid;
        const auto targetName = std::filesystem::weakly_canonical(external).wstring();
        const auto liveName = std::filesystem::weakly_canonical(path_).wstring();
        const std::wstring lockName = liveName + L".lock";
        std::error_code error;
        if (CompareStringOrdinal(targetName.c_str(), -1, liveName.c_str(), -1, TRUE) == CSTR_EQUAL ||
            CompareStringOrdinal(targetName.c_str(), -1, lockName.c_str(), -1, TRUE) == CSTR_EQUAL ||
            std::filesystem::equivalent(path_, external, error) ||
            std::filesystem::equivalent(lockName, external, error)) return Result::Invalid;
        std::filesystem::create_directories(path_.parent_path());
        Lock lock;
        const auto held = lock.Acquire(path_.wstring() + L".lock");
        if (held != Result::Ok) return held;
        Json root;
        const auto loaded = Load(importing ? external : path_, root);
        if (loaded == Result::Missing && !importing)
            root = Json::Parse("{\"schemaVersion\":1,\"sections\":{}}");
        else if (loaded != Result::Ok) return loaded;
        const auto& sections = root.At("sections").object;
        if (importing && validate)
            for (const auto& [name, section] : sections)
                if (!validate(name, Serialize(section))) return Result::Invalid;
        const auto registry = sections.find(plugin_settings_merge::detail::Section);
        if (registry != sections.end()) {
            for (const auto& entry : registry->second.object) {
                if (Serialize(entry.second).size() > MaximumPluginBytes) return Result::Invalid;
                const Json* current = nullptr;
                if (plugin_settings_merge::Lookup(root, entry.first, current) !=
                    plugin_settings_merge::Result::Ready) return Result::Invalid;
            }
        }
        const auto& target = importing ? path_ : external;
        if (importing) {
            Json previous;
            const Result live = Load(path_, previous);
            if (live != Result::Ok && live != Result::Missing) return live;
        }
        const auto bytes = Serialize(root) + '\n';
        if (bytes.size() > MaximumBytes) return Result::Invalid;
        return Save(target, bytes, std::filesystem::exists(target));
    } catch (...) { return Result::Io; }
}

std::filesystem::path Path() { return local_data::File(L"settings.json"); }
Result ReadSection(std::string_view name, std::string& output) noexcept {
    try { return Store(Path()).ReadSection(name, output); } catch (...) { return Result::Io; }
}
Result WriteSection(std::string_view name, std::string_view object) noexcept {
    try { return Store(Path()).WriteSection(name, object); } catch (...) { return Result::Io; }
}
Result WriteSections(std::string_view sectionsObject) noexcept {
    try { return Store(Path()).WriteSections(sectionsObject); } catch (...) { return Result::Io; }
}
Result CompareExchangeSection(std::string_view name, const std::string* expected,
    std::string_view object) noexcept {
    try { return Store(Path()).CompareExchangeSection(name, expected, object); }
    catch (...) { return Result::Io; }
}
}
