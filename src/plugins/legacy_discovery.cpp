#include "legacy_discovery.hpp"
#include "loader_win32.hpp"
#include "legacy_factory.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include <fstream>

namespace mikumikustudio::plugins {
namespace {
constexpr unsigned kDiscoverySchema = 7;
constexpr size_t kCacheLimit = 16 * 1024 * 1024;
bool Plain(const fs::path& path) {
    auto a = GetFileAttributesW(win32_file_path::Extended(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}
void CheckParents(fs::path path) {
    for (;;) {
        if (!Plain(path)) throw std::runtime_error("cache path is missing or a reparse point");
        const auto parent = path.parent_path();
        if (parent == path || parent.empty()) break;
        path = parent;
    }
}
class DiscoveryCacheLock {
    HANDLE file_ = INVALID_HANDLE_VALUE;
    OVERLAPPED offset_{};
public:
    explicit DiscoveryCacheLock(const fs::path& directory) {
        CheckParents(directory);
        const auto path = win32_file_path::Extended(directory / L"legacy-discovery.lock");
        file_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open discovery cache lock");
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file_, &info) || info.nNumberOfLinks != 1 ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
            CloseHandle(file_);
            throw std::runtime_error("invalid discovery cache lock");
        }
        const auto start = GetTickCount64();
        for (;;) {
            if (LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &offset_)) return;
            const auto error = GetLastError();
            if (error != ERROR_LOCK_VIOLATION || GetTickCount64() - start >= 2000) {
                CloseHandle(file_);
                throw std::runtime_error("cannot lock discovery cache (Win32 " + std::to_string(error) + ")");
            }
            Sleep(10);
        }
    }
    ~DiscoveryCacheLock() {
        UnlockFileEx(file_, 0, 1, 0, &offset_);
        CloseHandle(file_);
    }
    DiscoveryCacheLock(const DiscoveryCacheLock&) = delete;
    DiscoveryCacheLock& operator=(const DiscoveryCacheLock&) = delete;
};
struct File {
    HANDLE handle;
    explicit File(const fs::path& path) : handle(CreateFileW(win32_file_path::Extended(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {
        if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot inspect plugin file");
    }
    ~File() { CloseHandle(handle); }
    std::string Stamp() const {
        BY_HANDLE_FILE_INFORMATION info{};
        FILE_BASIC_INFO basic{};
        if (!GetFileInformationByHandle(handle, &info) ||
                !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
            throw std::runtime_error("cannot identify ordinary plugin file");
        std::string value;
        for (auto n : {uint64_t(info.dwVolumeSerialNumber), uint64_t(info.nFileIndexHigh), uint64_t(info.nFileIndexLow),
                uint64_t(info.nFileSizeHigh), uint64_t(info.nFileSizeLow), uint64_t(basic.LastWriteTime.QuadPart),
                uint64_t(basic.ChangeTime.QuadPart)}) value += std::to_string(n) + ":";
        return value;
    }
};
bool HasFactory(const std::set<std::string>& exports) {
    for (const auto* name : {"create1", "create2", "create3", "create4", "createArray3", "createArray4"})
        if (exports.count(name)) return true;
    return false;
}
std::string AutomaticIdentity(const fs::path& file) {
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char ch : Utf8(Lower(file.filename().native()))) { hash ^= ch; hash *= 1099511628211ull; }
    constexpr char digits[] = "0123456789abcdef";
    std::string result = "auto.legacy.";
    for (int shift = 60; shift >= 0; shift -= 4) result += digits[(hash >> shift) & 15];
    return result;
}
Manifest Automatic(const fs::path& file, const std::string& hash, const std::string& profile) {
    Manifest m;
    m.file = m.entry = file; m.package = file.parent_path(); m.legacyEntrySha256 = hash;
    m.kind = Manifest::Kind::LegacyMmdPlugin; m.minWindows = {6, 1, 0}; m.legacyProfile = profile;
    if (profile == "mme_callbacks") {
        if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::runtime_error("invalid cached MME digest");
        m.kind = Manifest::Kind::LegacyMme; m.major = 0; m.legacyProfile.clear();
        m.id = "org.mikumikustudio.legacy.mme"; m.name = "MMEffect"; m.implicitManifest = true;
    } else if (profile == "mmd_plugin_auto") {
        m.id = AutomaticIdentity(file); m.name = Utf8(file.stem().native());
        m.major = 0; // Selected from version() after dependency preflight and loading.
        DiscoverAdjacentDependencies(m);
    } else if (profile == "dll_entry") {
        m.id = AutomaticIdentity(file); m.name = Utf8(file.stem().native());
        m.major = 0; // No MMDPlugin factory; runs via DllMain under Facade import hooks.
        DiscoverAdjacentDependencies(m);
    } else throw std::runtime_error("unrecognized cached legacy profile");
    return m;
}
}
std::string JsonQuote(std::string_view input) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : input) {
        if (c == '\\' || c == '"') { out += '\\'; out += char(c); }
        else if (c < 32) { out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
        else out += char(c);
    }
    return out + '"';
}
LegacyDiscovery::LegacyDiscovery(const fs::path& root, Discovery& result, bool useCache)
    : root_(root), result_(result) {
    if (!useCache) return;
    cache_ = root.parent_path() / L"cache/plugins/legacy-discovery.json";
    try {
        if (!fs::exists(win32_file_path::Extended(cache_))) return;
        std::string bytes;
        {
            // Replace-existing on Windows can fail while another scanner has
            // the old JSON open. Lock only the shared file I/O, not scanning.
            DiscoveryCacheLock lock(cache_.parent_path());
            if (!fs::exists(win32_file_path::Extended(cache_))) return;
            PackageFile(cache_.parent_path(), "legacy-discovery.json");
            bytes = ReadFile(win32_file_path::Extended(cache_), kCacheLimit);
        }
        const auto json = Json::Parse(bytes, kCacheLimit);
        if (json.At("schemaVersion").UInt() != kDiscoverySchema || json.At("root").String() != Utf8(Lower(root.native()))) return;
        for (const auto& item : json.At("files").Items()) {
            if (previous_.size() >= 32768) throw std::runtime_error("discovery cache limit");
            previous_.emplace(item.At("path").String(), Entry{item.At("stamp").String(), item.At("hash").String(),
                item.At("profile").String(), item.At("error").String()});
        }
    } catch (const std::exception&) {
        previous_.clear(); result_.diagnostics.push_back("legacy discovery cache ignored; rebuilding");
    }
}
bool LegacyDiscovery::Inspect(const fs::path& file) {
    if (current_.size() >= 32768) throw std::runtime_error("discovery DLL limit");
    const auto key = Utf8(Lower(file.lexically_relative(root_).native()));
    try {
        PackageFile(root_, Utf8(file.lexically_relative(root_).native()));
        File locked(file);
        Entry entry; entry.stamp = locked.Stamp();
        const auto old = previous_.find(key);
        if (old != previous_.end() && old->second.stamp == entry.stamp) {
            entry = old->second; ++result_.cachedDlls;
        } else {
            ++result_.inspectedDlls;
            try {
                const auto exports = InspectLegacyExports(file);
                // Hash only plausible plugins. Ordinary dependencies are also cached.
                const bool hasMme = (exports.count("OnCreateModel") || exports.count("OnDeleteModel")) &&
                                    (exports.count("OnDrawPrimitive") || exports.count("OnDrawIndexedPrimitive"));
                if (hasMme && !MissingMmeCallback(exports)) {
                    // Hybrid DLLs exporting both MME callbacks and MMDPlugin factories
                    // load once during graphics startup; legacy_mmd_plugin attaches their
                    // MMDPlugin entry points to the same loaded module.
                    entry.hash = Sha256(file);
                    entry.profile = "mme_callbacks";
                } else if (HasFactory(exports)) {
                    entry.hash = Sha256(file);
                    if (!exports.count("version")) entry.error = "legacy plugin missing direct export version";
                    else if (!HasUsableLegacyFactory(exports)) entry.error = "legacy plugin has no matching direct create/destroy exports";
                    else entry.profile = "mmd_plugin_auto";
                } else if (hasMme) {
                    if (const auto* missing = MissingMmeCallback(exports))
                        entry.error = std::string("legacy MME missing direct export ") + missing;
                }
            } catch (const std::exception& e) { entry.error = std::string("DLL inspection failed: ") + e.what(); }
        }
        current_.emplace(key, entry);
        if (!entry.error.empty()) {
            const auto error = Utf8(file.native()) + ": " + entry.error;
            result_.diagnostics.push_back(error); result_.errors.push_back(error);
        }
        if (!entry.profile.empty()) {
            result_.packages.push_back(Automatic(file, entry.hash, entry.profile));
            return true;
        }
    } catch (const std::exception& e) { const auto error = Utf8(file.native()) + ": " + e.what(); result_.diagnostics.push_back(error); result_.errors.push_back(error); }
    return false;
}
bool LegacyDiscovery::PromoteDllEntry(const fs::path& file) {
    const auto key = Utf8(Lower(file.lexically_relative(root_).native()));
    auto it = current_.find(key);
    if (it == current_.end() || !it->second.error.empty() || !it->second.profile.empty()) return false;
    try {
        // Confirm the file is a readable x64 PE before promoting it as a DllMain-only legacy plugin.
        (void)InspectLegacyExports(file);
        it->second.hash = Sha256(file);
        it->second.profile = "dll_entry";
        result_.packages.push_back(Automatic(file, it->second.hash, it->second.profile));
        return true;
    } catch (const std::exception& e) {
        it->second.error = std::string("DLL inspection failed: ") + e.what();
        const auto error = Utf8(file.native()) + ": " + it->second.error;
        result_.diagnostics.push_back(error); result_.errors.push_back(error);
        return false;
    }
}
void LegacyDiscovery::Save() noexcept {
    if (cache_.empty()) return;
    try {
        auto parent = root_.parent_path(); CheckParents(parent);
        for (const auto* part : {L"cache", L"plugins"}) {
            parent /= part; fs::create_directory(win32_file_path::Extended(parent)); CheckParents(parent);
        }
        std::string json = "{\"schemaVersion\":" + std::to_string(kDiscoverySchema) +
            ",\"root\":" + JsonQuote(Utf8(Lower(root_.native()))) + ",\"files\":[";
        bool comma = false;
        for (const auto& [path, entry] : current_) {
            if (comma) json += ','; comma = true;
            json += "{\"path\":" + JsonQuote(path) + ",\"stamp\":" + JsonQuote(entry.stamp) +
                ",\"hash\":" + JsonQuote(entry.hash) + ",\"profile\":" + JsonQuote(entry.profile) +
                ",\"error\":" + JsonQuote(entry.error) + "}";
        }
        json += "]}\n";
        if (json.size() > kCacheLimit) throw std::runtime_error("discovery cache size limit");
        DiscoveryCacheLock lock(parent);
        if (fs::exists(win32_file_path::Extended(cache_))) {
            PackageFile(parent, "legacy-discovery.json");
            if (result_.inspectedDlls == 0 && previous_.size() == current_.size()) return;
        }
        const auto nativeCache = win32_file_path::Extended(cache_);
        const auto temporary = win32_file_path::Extended(parent / (L"legacy-discovery-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".tmp"));
        HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create discovery cache");
        DWORD written = 0;
        const bool ok = WriteFile(handle, json.data(), DWORD(json.size()), &written, nullptr) && written == json.size();
        CloseHandle(handle);
        if (!ok || !MoveFileExW(temporary.c_str(), nativeCache.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const auto error = GetLastError();
            DeleteFileW(temporary.c_str());
            throw std::runtime_error("cannot publish discovery cache (Win32 " + std::to_string(error) + ")");
        }
    } catch (const std::exception& e) {
        try { result_.diagnostics.push_back(std::string("legacy discovery cache unavailable: ") + e.what()); } catch (...) {}
    }
}
}
