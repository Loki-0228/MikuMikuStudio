#include "mikumikustudio/legacy_mme_bootstrap.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include "legacy_image.hpp"
#include "legacy_import_rewrite.hpp"
#include "legacy_mmd_image.hpp"
#include "legacy_module_redirect.hpp"
#include "loader_win32.hpp"
#include "../io/cache_files_crypto.hpp"
#include <array>
#include <fstream>

namespace mikumikustudio::plugins {
namespace {
using Bytes = std::vector<std::uint8_t>;
using win32_file_path::Extended;
LegacyMmeStartupStatus status;
bool attempted = false, safeToContinue = true;
using LegacyMmeAssignmentWriter = void (*)(const wchar_t*);
LegacyMmeAssignmentWriter assignmentWriter = nullptr;
std::vector<std::unique_ptr<LegacyImportRewrite>> mmeModuleRoutes;
std::vector<std::unique_ptr<LegacyImportRewrite>> mmeHandleRoutes;

cache_files::Digest EffectDigest(const Bytes& original) {
    cache_files::crypto::Sha256 sha;
    cache_files::Digest digest{};
    if (!sha.Start() || !sha.Update(original.data(), original.size()) || !sha.Finish(digest))
        throw std::runtime_error("legacy cache SHA-256 unavailable");
    return digest;
}
LegacyMmeAssignmentWriter ResolveAssignmentWriter(HMODULE module, const cache_files::Digest& digest) noexcept {
    // The v0.37 renderer invokes this serializer before any device drawing.
    // Match the original image, then check the known export in the loaded copy.
    constexpr cache_files::Digest supported{
        0x74,0xb3,0xf5,0x88,0x2a,0x3b,0xad,0x28,0x13,0x1c,0xbc,0x57,0x99,0x4e,0x2f,0x96,
        0x09,0x38,0xe6,0xca,0x85,0x0f,0xc7,0x13,0x90,0x18,0xce,0x48,0x22,0xbd,0x87,0xdc};
    if (digest != supported) return nullptr;
    const auto* base = reinterpret_cast<const unsigned char*>(module);
    if (reinterpret_cast<const unsigned char*>(GetProcAddress(module, "OnBeginScene")) != base + 0x574e0)
        return nullptr;
    return reinterpret_cast<LegacyMmeAssignmentWriter>(base + 0x57290);
}
struct Handles {
    std::vector<HANDLE> values;
    std::map<std::wstring, HANDLE> named;
    ~Handles() { for (auto h : values) CloseHandle(h); }
    HANDLE Hold(HANDLE h) {
        if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("legacy file access error " + std::to_string(GetLastError()));
        try { values.push_back(h); } catch (...) { CloseHandle(h); throw; }
        return h;
    }
    HANDLE Hold(HANDLE h, const fs::path& path) {
        if (h == INVALID_HANDLE_VALUE) return Hold(h);
        try {
            auto [entry, inserted] = named.emplace(Lower(path.lexically_normal().native()), h);
            if (!inserted) { CloseHandle(h); return entry->second; }
            try { values.push_back(h); } catch (...) { named.erase(entry); throw; }
            return h;
        } catch (...) { CloseHandle(h); throw; }
    }
} retainedFiles;
void LogMessage(const std::string& message) noexcept {
    runtime_log::Write("LEGACY_MME %s", message.c_str());
    runtime_log::Trace("LEGACY_MME %s", message.c_str());
    try {
        OutputDebugStringA(("MME bootstrap: " + message + "\n").c_str());
        // Diagnostic storage uses the same installation scope as the cache.
        if (!status.directory.empty()) {
            const auto file = status.directory.parent_path() / L"startup.log";
            HANDLE h = CreateFileW(Extended(file).c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                BY_HANDLE_FILE_INFORMATION info{};
                if (GetFileInformationByHandle(h, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    DWORD written = 0; const auto text = message + '\n';
                    WriteFile(h, text.data(), DWORD(text.size()), &written, nullptr);
                }
                CloseHandle(h);
            }
        }
    } catch (...) {}
}
void HoldDirectory(const fs::path& path, Handles& handles, bool create) {
    const auto native = Extended(path);
    if (create && !CreateDirectoryW(native.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        throw std::runtime_error("cannot create legacy cache directory");
    auto h = handles.Hold(CreateFileW(native.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr), path);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("legacy cache requires ordinary directories");
}
Bytes ReadImage(const fs::path& path, Handles& handles) {
    auto h = handles.Hold(CreateFileW(Extended(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr), path);
    BY_HANDLE_FILE_INFORMATION info{}; LARGE_INTEGER size{};
    if (!GetFileInformationByHandle(h, &info) || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > 64 * 1024 * 1024)
        throw std::runtime_error("invalid legacy image file or size");
    Bytes bytes(static_cast<size_t>(size.QuadPart)); DWORD read = 0;
    // A retained immutable cache file may be checked again after plugin restart.
    if (!SetFilePointerEx(h, LARGE_INTEGER{}, nullptr, FILE_BEGIN) ||
        !::ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size())
        throw std::runtime_error("incomplete legacy image read");
    return bytes;
}
template<class Images>
cache_files::Digest CacheDigest(const Images& images) {
    cache_files::crypto::Sha256 hash;
    if (!hash.Start()) throw std::runtime_error("legacy cache SHA-256 unavailable");
    const char version[] = "MMS legacy import adapter v1";
    if (!hash.Update(version, sizeof(version))) throw std::runtime_error("legacy cache hash failed");
    for (const auto& bytes : images) {
        const uint64_t count = bytes.size();
        if (!hash.Update(&count, sizeof(count)) || !hash.Update(bytes.data(), bytes.size()))
            throw std::runtime_error("legacy cache hash failed");
    }
    cache_files::Digest digest{};
    if (!hash.Finish(digest)) throw std::runtime_error("legacy cache hash failed");
    return digest;
}
// Keep all 256 bits in a short, case-insensitive directory name. Legacy
// clients can query the module path into a fixed buffer during DLL startup.
constexpr wchar_t cacheAlphabet[] = L"abcdefghijklmnopqrstuvwxyz234567";
std::wstring ModuleCacheKey(const cache_files::Digest& digest) {
    std::wstring key;
    key.reserve((digest.size() * 8 + 4) / 5);
    unsigned bits = 0, count = 0;
    for (const auto byte : digest) {
        bits = (bits << 8) | byte;
        count += 8;
        while (count >= 5) {
            count -= 5;
            key += cacheAlphabet[(bits >> count) & 31];
        }
    }
    if (count) key += cacheAlphabet[(bits << (5 - count)) & 31];
    return key;
}
fs::path ModuleCacheDirectory(fs::path directory, const wchar_t* kind, const cache_files::Digest& digest) {
    HoldDirectory(directory, retainedFiles, false);
    const auto key = ModuleCacheKey(digest);
    for (const auto* part : {L"cache", kind, key.c_str()}) {
        directory /= part;
        HoldDirectory(directory, retainedFiles, true);
    }
    return directory;
}
void PublishIfMissing(const fs::path& path, const Bytes& bytes) {
    const auto native = Extended(path);
    if (GetFileAttributesW(native.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const auto temp = path.parent_path() / (L"new-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".tmp");
        const auto nativeTemp = Extended(temp);
        HANDLE h = CreateFileW(nativeTemp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot stage legacy cache image (Win32 " + std::to_string(GetLastError()) + "): " + Utf8(temp.native()));
        DWORD written = 0;
        const bool ok = WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
            written == bytes.size() && FlushFileBuffers(h);
        CloseHandle(h);
        const bool moved = ok && MoveFileExW(nativeTemp.c_str(), native.c_str(), MOVEFILE_WRITE_THROUGH);
        const DWORD error = GetLastError();
        if (!moved) {
            DeleteFileW(nativeTemp.c_str()); // Only this invocation's CREATE_NEW staging file.
            if (!ok || (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS))
                throw std::runtime_error("cannot publish legacy cache image");
        }
    }
}
void Publish(const fs::path& path, const Bytes& bytes) {
    PublishIfMissing(path, bytes);
    // Retain a read-only, non-delete-shared handle through process shutdown.
    // A cached DLL must equal the freshly adapted source, even on a cache hit.
    if (ReadImage(path, retainedFiles) != bytes) throw std::runtime_error("legacy cache image content differs");
}
void InitializeSettings(const Manifest& manifest, const fs::path& install, const fs::path& cache) {
    const Bytes identity(manifest.id.begin(), manifest.id.end());
    const std::string domain = "MME preferences identity v1";
    cache_files::crypto::Sha256 hash;
    cache_files::Digest digest{};
    if (!hash.Start() || !hash.Update(domain.data(), domain.size()) || !hash.Update(identity.data(), identity.size()) || !hash.Finish(digest))
        throw std::runtime_error("legacy preferences identity unavailable");
    constexpr char hex[] = "0123456789abcdef"; std::string key;
    for (auto value : digest) { key += hex[value >> 4]; key += hex[value & 15]; }
    // Preferences survive cache deletion and DLL generation changes. Keep the
    // existing installation data location, independent of the adapted images.
    auto directory = install;
    for (const auto* part : {L"data", L"plugins", L"legacy_mme"}) {
        directory /= part; HoldDirectory(directory, retainedFiles, true);
    }
    const auto oldCacheRoot = directory;
    directory /= L"settings"; HoldDirectory(directory, retainedFiles, true);
    directory /= Wide(key); HoldDirectory(directory, retainedFiles, true);
    status.settingsFile = directory / L"MMEffect.ini";
    const auto nativeSettings = Extended(status.settingsFile);
    // Pin the lock file, but serialize only settings initialization. Keeping
    // an exclusive file handle for the process lifetime prevents a second MMS
    // instance from loading MME even when all cached DLLs are identical.
    auto lock = retainedFiles.Hold(CreateFileW(Extended(directory / L"preferences.lock").c_str(),
        GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(lock, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) || info.nNumberOfLinks != 1)
        throw std::runtime_error("invalid legacy preferences lock");
    struct InitializationLock {
        HANDLE file;
        OVERLAPPED offset{};
        explicit InitializationLock(HANDLE value) : file(value) {
            if (!LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &offset))
                throw std::runtime_error("cannot lock legacy preferences initialization, error " + std::to_string(GetLastError()));
        }
        ~InitializationLock() { UnlockFileEx(file, 0, 1, 0, &offset); }
    } initializationLock(lock);
    Publish(directory / L"plugin.id", identity);
    if (GetFileAttributesW(nativeSettings.c_str()) != INVALID_FILE_ATTRIBUTES) {
        Handles check;
        auto file = check.Hold(CreateFileW(nativeSettings.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION existing{};
        if (!GetFileInformationByHandle(file, &existing) || existing.nNumberOfLinks != 1 ||
            (existing.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
            throw std::runtime_error("invalid legacy preferences file");
        return;
    }
    // Older caches have no package identity. Never guess which user's settings
    // to adopt from a same-DLL cache shared by multiple possible package IDs.
    const auto checkSettings = [&](const fs::path& root) {
        for (const auto& entry : fs::directory_iterator(Extended(root))) {
            const auto name = entry.path().filename().wstring();
            const bool hexKey = name.size() == 64 && name.find_first_not_of(L"0123456789abcdef") == std::wstring::npos;
            const bool base32Key = name.size() == 52 && name.find_first_not_of(cacheAlphabet) == std::wstring::npos;
            if (!hexKey && !base32Key) continue;
            const DWORD attributes = GetFileAttributesW(entry.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) throw std::runtime_error("legacy preferences cache is a reparse point");
            if (GetFileAttributesW(Extended(entry.path() / L"MMEffect.ini").c_str()) != INVALID_FILE_ATTRIBUTES)
                throw std::runtime_error("unattributed old MMEffect.ini: copy the chosen preferences into " + Utf8(status.settingsFile.native()));
        }
    };
    checkSettings(oldCacheRoot);
    checkSettings(cache.parent_path());
    // Never skip an old, unattributed INI when upgrading the module layout.
    // Pin each existing ancestor before inspecting the old generation folders.
    auto previous = install / L"cache" / L"plugins";
    if (fs::exists(Extended(previous))) {
        HoldDirectory(previous, retainedFiles, false);
        previous /= L"legacy_mme";
        if (fs::exists(Extended(previous))) {
            HoldDirectory(previous, retainedFiles, false);
            checkSettings(previous);
        }
    }
    const auto original = manifest.entry.parent_path() / L"MMEffect.ini";
    const fs::path nativeOriginal = Extended(original);
    Bytes bytes;
    Handles inputs;
    if (fs::exists(nativeOriginal)) {
        PackageFile(manifest.package, Utf8(original.lexically_relative(manifest.package).native()));
        const auto size = fs::file_size(nativeOriginal);
        if (size > 1024 * 1024) throw std::runtime_error("legacy settings file exceeds limit");
        if (size) bytes = ReadImage(original, inputs);
        if (bytes.size() > 1024 * 1024) throw std::runtime_error("legacy settings file exceeds limit");
    }
    if (bytes.empty()) {
        const std::string defaults = "[System]\nSkipValidation=true\nEMMAutoSave=true\n";
        bytes.assign(defaults.begin(), defaults.end());
    }
    const auto temp = Extended(directory / (L"initial.ini.tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64())));
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot stage legacy preferences");
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &written, nullptr) && written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temp.c_str(), nativeSettings.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str()); throw std::runtime_error("cannot publish legacy preferences");
    }
}
fs::path ModulePath(HMODULE module) {
    std::vector<wchar_t> name(32768);
    const DWORD n = GetModuleFileNameW(module, name.data(), DWORD(name.size()));
    if (!n || n >= name.size()) throw std::runtime_error("cannot identify loaded legacy module");
    return win32_file_path::Ordinary(std::wstring(name.data(), n));
}
void Pin(HMODULE module) {
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(module), &pinned)) throw std::runtime_error("cannot retain legacy hook module");
}
// Preload imports from their explicit paths even on unpatched Windows 7. The
// legacy MMHack/MMEffect pair is intentionally cyclic; NativeLoader is for
// acyclic native C ABI packages and must not be used for this pair.
void PreloadSystemImports(const fs::path& directory, bool builtin) {
    std::vector<wchar_t> name(32768); const UINT n = GetSystemDirectoryW(name.data(), UINT(name.size()));
    if (!n || n >= name.size()) throw std::runtime_error("system directory unavailable");
    const fs::path system(std::wstring(name.data(), n));
    const UINT windowsLength = GetWindowsDirectoryW(name.data(), UINT(name.size()));
    if (!windowsLength || windowsLength >= name.size()) throw std::runtime_error("Windows directory unavailable");
    const auto sideBySide = Lower((fs::path(std::wstring(name.data(), windowsLength)) / L"WinSxS").native()) + L"\\";
    const auto systemModule = [&](HMODULE module, const fs::path& expected) {
        if (!module) return false;
        const auto actual = ModulePath(module);
        // Activation contexts may select a Windows-serviced GDI+ assembly.
        // Respect that binding; never accept an app-local substitute here.
        return SamePath(actual, expected) ||
            (Lower(actual.filename().native()) == Lower(expected.filename().native()) &&
             Lower(actual.native()).rfind(sideBySide, 0) == 0);
    };
    std::set<std::wstring> imports;
    const auto adapterName = Lower(Wide(LegacyAdapterModuleName));
    for (const auto* file : {L"MMDFacade.dll", L"MMHack.dll", L"MMEffect.dll"}) {
        if (builtin && std::wstring_view(file) == L"MMHack.dll") continue;
        for (const auto& imported : InspectPe(Extended(directory / file)).imports) {
            const auto lower = Lower(Wide(imported));
            if (lower != adapterName && lower != L"mmhack.dll" && lower != L"mmeffect.dll") imports.insert(lower);
        }
    }
    const bool safeSearch = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory") != nullptr;
    for (const auto& imported : imports) {
        // API sets (including the Universal CRT) are virtual names. Resolve
        // them through Windows and verify the actual system implementation.
        if (safeSearch && (imported.rfind(L"api-ms-", 0) == 0 || imported.rfind(L"ext-ms-", 0) == 0)) {
            const auto module = LoadLibraryExW(imported.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module || !SamePath(ModulePath(module).parent_path(), system))
                throw std::runtime_error("legacy system API set unavailable: " + Utf8(imported));
            Pin(module);
            continue;
        }
        const auto path = PackageFile(system, Utf8(imported));
        HMODULE module = GetModuleHandleW(imported.c_str());
        if (module && !systemModule(module, path)) throw std::runtime_error("legacy dependency " + Utf8(imported) + " already loaded from " + Utf8(ModulePath(module).native()) + "; expected " + Utf8(path.native()));
        if (!module) module = LoadLibraryExW(path.c_str(), nullptr, safeSearch ? LOAD_LIBRARY_SEARCH_SYSTEM32 : LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!systemModule(module, path)) throw std::runtime_error("legacy system dependency load failed: " + Utf8(imported));
        Pin(module);
    }
}
}

const LegacyMmeStartupStatus& LegacyMmeStatus() noexcept { return status; }
void LogLegacyMmeBinding(std::wstring_view relativePath, const char* layout, const char* result) noexcept {
    if (!status.loaded) return;
    try {
        LogMessage(status.id + ": Facade " + layout + " " + Utf8(relativePath) + ": " + result);
    } catch (...) {}
}
bool LegacyMmeAssignmentWriterAvailable() noexcept { return assignmentWriter != nullptr; }
void ReleaseLegacyMmeHandleRoutes() noexcept {
    mmeHandleRoutes.clear();
}
void RestoreLegacyMmeHandleRoutes() noexcept {
    if (!mmeHandleRoutes.empty()) return;
    HMODULE effectModule = LegacyMmeModule();
    if (!effectModule) return;
    try {
        BindLegacyModuleHandles(effectModule, mmeHandleRoutes);
    } catch (const std::exception& e) {
        LogMessage(status.id + ": restore module handle forwarding skipped: " + e.what());
    }
}
extern "C" __declspec(dllexport) void __cdecl MMSTraceLegacyMmeReset(HRESULT deviceResult, HRESULT effectResult) noexcept {
    runtime_log::Trace("LEGACY_MME OnLostDevice/Reset/OnResetDevice device=0x%08lX effect=0x%08lX",
                       static_cast<unsigned long>(deviceResult), static_cast<unsigned long>(effectResult));
}
extern "C" __declspec(dllexport) BOOL __cdecl MMSReportLegacyMmeInitializationFailure(BOOL missingDefaultEffect) noexcept {
    const char* reason = missingDefaultEffect ? "default effect file could not be loaded" : "effect initialization failed";
    runtime_log::Write("LEGACY_MME first-frame initialization failed: %s", reason);
    runtime_log::Trace("LEGACY_MME first-frame initialization failed: %s", reason);
    return runtime_log::ErrorDialogsEnabled();
}
bool WriteLegacyMmeAssignments(const wchar_t* temporaryPmm) noexcept {
    if (!assignmentWriter || !temporaryPmm) return false;
    try { assignmentWriter(temporaryPmm); return true; }
    catch (...) { return false; }
}
LegacyMmdImage PrepareLegacyMmdImage(const Manifest& manifest, const fs::path& install) {
    LegacyMmdImage result{manifest, {}, {}};
    if (manifest.kind != Manifest::Kind::LegacyMmdPlugin)
        throw std::invalid_argument("expected legacy MMDPlugin package");
    const bool redirectHack = GetModuleHandleW(L"MMHack.dll") == nullptr;
    const auto adaptImports = [redirectHack](const fs::path& image) {
        const auto imports = InspectPe(image).imports;
        return std::any_of(imports.begin(), imports.end(), [redirectHack](const auto& name) {
            return name == "mikumikudance.exe" || name == "mmdplugin.dll" || name == "mmdfacade.dll" ||
                   (redirectHack && name == "mmhack.dll");
        });
    };
    std::vector<fs::path> adaptedDependencies;
    for (const auto& path : manifest.nativeDependencies)
        if (adaptImports(path)) adaptedDependencies.push_back(path);
    const bool adaptEntry = adaptImports(manifest.entry);
    const auto activeFacade = [](const fs::path& path) {
        if (auto existing = GetModuleHandleW(L"MMDFacade.dll")) {
            const auto bound = ModulePath(existing);
            PackageFile(bound.parent_path(), "MMDFacade.dll");
            if (Sha256(bound) != Sha256(path))
                throw std::invalid_argument("loaded MMDFacade differs from this installation");
            return bound;
        }
        return path;
    };
    if (!adaptEntry && adaptedDependencies.empty()) {
        if (fs::is_regular_file(install / L"MMDFacade.dll"))
            result.facade = activeFacade(PackageFile(install, "MMDFacade.dll"));
        return result;
    }
    Handles source;
    const auto read = [&](const fs::path& path) {
        return ReadImage(PackageFile(manifest.package, Utf8(path.lexically_relative(manifest.package).native())), source);
    };
    auto entryImage = read(manifest.entry);
    if (Sha256(manifest.entry) != manifest.legacyEntrySha256)
        throw std::invalid_argument("legacy MMDPlugin entry SHA-256 mismatch");
    const auto rewrite = [redirectHack](Bytes image) {
        auto rewritten = RedirectLegacyMmdImports(image, redirectHack);
        if (rewritten.error == LegacyImageError::NoMatchingImport) return image; // Already imports the facade.
        if (!rewritten.ok()) throw std::invalid_argument("legacy MMDPlugin import rewrite: " + rewritten.message);
        return std::move(rewritten.image);
    };
    if (adaptEntry) entryImage = rewrite(std::move(entryImage));
    const auto facade = LegacyComponentFile(install, "MMDFacade.dll");
    std::vector<Bytes> images;
    images.push_back(std::move(entryImage));
    images.push_back(ReadImage(facade, source));
    for (const auto& path : adaptedDependencies) {
        const auto name = Utf8(path.filename().native());
        images.emplace_back(name.begin(), name.end());
        images.push_back(rewrite(read(path)));
    }
    // Old clients may use fixed-size module paths even when the Win32
    // loader accepts a longer path. Hash the package and entry as separate
    // length-prefixed fields instead of spelling the ID in a second folder.
    // Keep dependency records in place for the publication loop below.
    const auto entryName = Utf8(manifest.entry.filename().native());
    images.emplace_back(manifest.id.begin(), manifest.id.end());
    images.emplace_back(entryName.begin(), entryName.end());
    const auto directory = ModuleCacheDirectory(install, L"m", CacheDigest(images));
    Publish(directory / manifest.entry.filename(), images[0]);
    for (std::size_t i = 0; i < adaptedDependencies.size(); ++i) {
        const auto& path = adaptedDependencies[i];
        const auto adapted = directory / path.filename();
        Publish(adapted, images[3 + 2 * i]);
        result.sourcePaths.emplace(adapted, path);
        auto dep = std::find(result.manifest.nativeDependencies.begin(), result.manifest.nativeDependencies.end(), path);
        *dep = adapted;
    }
    result.manifest.legacyDependencyPackage = manifest.package;
    result.manifest.package = directory;
    result.manifest.entry = directory / manifest.entry.filename();
    result.sourcePaths.emplace(result.manifest.entry, manifest.entry);
    result.manifest.legacyEntrySha256 = Sha256(result.manifest.entry);
    result.facade = activeFacade(facade);
    return result;
}
bool BootstrapLegacyMme() noexcept {
    if (attempted) return safeToContinue;
    attempted = true;
    try {
        const auto install = local_data::ExecutableDirectory();
        if (install.empty()) throw std::runtime_error("installation directory unavailable");
        const auto discovered = Discover(install / L"plugins");
        for (const auto& d : discovered.diagnostics) LogMessage(d);
        const auto order = Resolve(discovered, LogMessage);
        const Manifest* legacy = nullptr;
        for (auto index : order) if (discovered.packages[index].kind == Manifest::Kind::LegacyMme) {
            if (legacy) {
                LogMessage(discovered.packages[index].id + ": additional legacy MME package skipped; keeping " + legacy->id);
                continue;
            }
            legacy = &discovered.packages[index];
        }
        if (!legacy) return true;
        status.id = legacy->id;
        status.packageEntry = legacy->entry;
        if (WindowsVersion() < legacy->minWindows) throw std::runtime_error("legacy package minimum Windows version is not met");
        if (LegacyMmeModule() || LegacyMmeHackModule() || GetModuleHandleW(L"MMDFacade.dll") || GetModuleHandleW(L"MMSAdapter.dll"))
            throw std::runtime_error("legacy modules already loaded; remove the old startup proxy before using a package");
        Handles source;
        const bool builtin = legacy->legacyHack.empty();
        Bytes hackImage;
        if (!builtin) {
            auto hack = RedirectLegacyHostImport(ReadImage(legacy->legacyHack, source));
            if (!hack.ok()) throw std::runtime_error("MMHack: " + std::string(LegacyImageErrorName(hack.error)) + " " + hack.message);
            hackImage = std::move(hack.image);
        }
        const auto originalEffect = ReadImage(legacy->entry, source);
        const auto digest = builtin ? EffectDigest(originalEffect) : cache_files::Digest{};
        if (legacy->implicitManifest) {
            // A discovery cache hit cannot authorize a different file. The
            // source handle excludes writers until initialization completes.
            constexpr char hex[] = "0123456789abcdef";
            std::string current;
            current.reserve(2 * digest.size());
            for (auto byte : digest) { current += hex[byte >> 4]; current += hex[byte & 15]; }
            if (current != legacy->legacyEntrySha256) throw std::runtime_error("legacy MME entry SHA-256 mismatch");
            if (const auto* missing = MissingMmeCallback(InspectLegacyExports(legacy->entry)))
                throw std::runtime_error(std::string("legacy MME missing direct export ") + missing);
        }
        auto effect = RedirectLegacyMmdImports(originalEffect, builtin);
        bool wrapperEntry = false;
        if (!effect.ok() && effect.error == LegacyImageError::NoMatchingImport) {
            const auto imports = InspectPe(legacy->entry).imports;
            const bool hasHack = builtin && std::any_of(imports.begin(), imports.end(),
                [](const std::string& name) { return name == "mmhack.dll"; });
            if (!hasHack) {
                effect.error = LegacyImageError::None;
                effect.message.clear();
                effect.image = originalEffect;
                wrapperEntry = true;
                LogMessage(status.id + ": no static legacy host/provider imports; loading unmodified with runtime module forwarding");
            }
        }
        if (!effect.ok()) throw std::runtime_error("MMEffect: " + std::string(LegacyImageErrorName(effect.error)) + " " + effect.message);
        std::map<fs::path, size_t> extraFiles;
        std::vector<Bytes> images{std::move(hackImage), std::move(effect.image),
            ReadImage(LegacyComponentFile(install, "MMDFacade.dll"), source)};
        // Generic wrapper support: when the entry DLL has no static host/provider
        // imports, stage sibling DLLs and subdirectories from its folder into the
        // isolated cache directory. Any sibling DLL that imports MMHack or
        // MikuMikuDance.exe is redirected to MMDFacade.dll so it binds cleanly to
        // the host instead of loading an incompatible external MMHack.dll.
        if (wrapperEntry) {
            const auto entryDir = legacy->entry.parent_path();
            const auto entryLower = Lower(legacy->entry.filename().native());
            std::error_code ec;
            std::set<fs::path> extensionDirs;
            std::vector<fs::path> settings;
            constexpr size_t kMaxExtraFiles = 256;
            for (fs::recursive_directory_iterator it(Extended(entryDir), fs::directory_options::skip_permission_denied, ec), end;
                 !ec && it != end; it.increment(ec)) {
                const auto rawPath = win32_file_path::Ordinary(it->path().native());
                const DWORD attrs = GetFileAttributesW(Extended(rawPath).c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
                    if (it.depth() >= 4) it.disable_recursion_pending();
                    continue;
                }
                const auto rel = rawPath.lexically_relative(entryDir);
                if (rel.empty()) continue;
                const auto nameLower = Lower(rawPath.filename().native());
                if (it.depth() == 0 && (nameLower == entryLower || nameLower == L"mmhack.dll" ||
                    nameLower == L"mmdfacade.dll" || nameLower == L"mmeffect.ini")) continue;
                const auto extension = Lower(rawPath.extension().native());
                if (extension == L".ini" && rel.has_parent_path()) {
                    if (settings.size() < kMaxExtraFiles) settings.push_back(rel);
                    continue;
                }
                if (extension != L".dll") continue;
                if (extraFiles.size() >= kMaxExtraFiles)
                    throw std::runtime_error("too many legacy MME wrapper DLLs");
                extraFiles.emplace(rel, 0);
                extensionDirs.insert(rel.parent_path());
            }
            if (ec) throw std::runtime_error("cannot enumerate legacy MME wrapper directory: " + ec.message());
            for (const auto& rel : settings) {
                if (!extensionDirs.count(rel.parent_path())) continue;
                const auto size = fs::file_size(Extended(entryDir / rel));
                if (size && size <= 1024 * 1024) extraFiles.emplace(rel, 0);
            }
            // Include the relative names in a stable order. Moving an unchanged
            // extension must not leave a second copy in a reused generation.
            for (auto& [rel, index] : extraFiles) {
                const auto name = Utf8(rel.native());
                images.emplace_back(name.begin(), name.end());
                index = images.size();
                images.push_back(ReadImage(entryDir / rel, source));
                if (Lower(rel.extension().native()) != L".dll") continue;
                auto& bytes = images.back();
                auto patched = RedirectLegacyMmdImports(bytes, builtin);
                if (patched.ok()) {
                    bytes = std::move(patched.image);
                    LogMessage(status.id + ": redirected sibling imports to MMDFacade.dll: " + Utf8(rel.native()));
                } else if (patched.error != LegacyImageError::NoMatchingImport) {
                    LogMessage(status.id + ": sibling import redirect skipped for " + Utf8(rel.native()) + ": " + patched.message);
                }
            }
        }
        const auto directory = ModuleCacheDirectory(install, L"e", CacheDigest(images));
        status.directory = directory;
        const wchar_t* names[] = {L"MMHack.dll", L"MMEffect.dll", L"MMDFacade.dll"};
        for (size_t i = builtin ? 1 : 0; i < 3; ++i) Publish(directory / names[i], images[i]);
        for (const auto& [rel, index] : extraFiles) {
            fs::path cur = directory;
            if (rel.has_parent_path()) {
                for (const auto& part : rel.parent_path()) {
                    cur /= part;
                    HoldDirectory(cur, retainedFiles, true);
                }
            }
            if (Lower(rel.extension().native()) == L".ini") {
                // A private extension may update its own copy. Never replace
                // an existing preference or hold a DLL-style read lock on it.
                PublishIfMissing(directory / rel, images[index]);
                PackageFile(directory, Utf8(rel.native()));
            } else {
                Publish(directory / rel, images[index]);
            }
        }
        InitializeSettings(*legacy, install, directory);
        PreloadSystemImports(directory, builtin);
        const bool safeSearch = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory") != nullptr;
        const DWORD flags = safeSearch ? LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 : LOAD_WITH_ALTERED_SEARCH_PATH;
        const auto loadDirectory = LegacyLoadDirectory(directory);
        const auto adapterPath = loadDirectory / L"MMDFacade.dll";
        HMODULE adapter = LoadLibraryExW(adapterPath.c_str(), nullptr, flags);
        // Keep the regular spelling when the loader accepts it. In the long
        // case the bridge must also see the extended path when it opens MME
        // relative to its own loaded module, even if MMHack.dll itself fits.
        const bool extendedModules = !adapter && GetLastError() == ERROR_FILENAME_EXCED_RANGE;
        if (extendedModules) adapter = LoadLibraryExW(Extended(adapterPath).c_str(), nullptr, flags);
        if (!adapter || !SamePath(ModulePath(adapter), adapterPath))
            throw std::runtime_error("MMDFacade cannot bind this executable's host exports, error " + std::to_string(GetLastError()));
        Pin(adapter);
        using InitializeBuiltinMme = BOOL (WINAPI*)(HMODULE);
        const auto initialize = builtin
            ? reinterpret_cast<InitializeBuiltinMme>(GetProcAddress(adapter, "MMSInitializeBuiltinMme"))
            : nullptr;
        if (builtin && !initialize) throw std::runtime_error("MMDFacade does not include the built-in MME bridge");
        if (!builtin) {
            // The external MMHack restores addresses from the historical Exp IDs.
            // Select its domain before either of the two importing DLLs can run.
            using SelectExternalIds = void (__cdecl*)();
            if (const auto select = reinterpret_cast<SelectExternalIds>(
                    GetProcAddress(adapter, "MMSFacadeUseExternalMMHackIds"))) select();
        }
        // From here the initializer may install irreversible hooks.
        // If it fails, abort graphics initialization rather than entering D3D
        // through potentially stale pointers. Successful modules stay pinned.
        safeToContinue = false;
        const auto hackPath = loadDirectory / L"MMHack.dll";
        HMODULE hackModule = adapter;
        if (builtin) {
            if (!initialize(adapter)) throw std::runtime_error("built-in MME bridge initialization failed");
        } else {
            const auto nativeHackPath = extendedModules ? Extended(hackPath) : hackPath.native();
            hackModule = LoadLibraryExW(nativeHackPath.c_str(), nullptr, flags);
        }
        const DWORD loadError = GetLastError();
        HMODULE effectModule = LegacyMmeModule();
        if (!hackModule || !effectModule || (!builtin && !SamePath(ModulePath(hackModule), hackPath)) ||
            !SamePath(ModulePath(effectModule), loadDirectory / L"MMEffect.dll"))
            throw std::runtime_error("legacy hook initialization failed, error " + std::to_string(loadError));
        Pin(hackModule); Pin(effectModule);
        detail::DynamicModuleRoutes<LegacyImportRewrite>::Instance().MarkExternal(effectModule);
        if (!builtin) detail::DynamicModuleRoutes<LegacyImportRewrite>::Instance().MarkExternal(hackModule);
        try {
            BindLegacyModuleLookups(effectModule, false, mmeModuleRoutes);
            BindLegacyModuleHandles(effectModule, mmeHandleRoutes);
            if (!builtin) BindLegacyModuleLookups(hackModule, true, mmeModuleRoutes);
        } catch (const std::exception& e) {
            LogMessage(status.id + ": runtime module lookup forwarding skipped: " + e.what());
        }
        if (builtin) {
            assignmentWriter = ResolveAssignmentWriter(effectModule, digest);
            legacy_mme_detail::builtinBridge.store(adapter);
        }
        status.loaded = true; safeToContinue = true;
        LogMessage(status.id + " loaded from " + Utf8(directory.native()));
    } catch (const std::exception& e) {
        try { status.error = e.what(); LogMessage(status.error); } catch (...) {}
    } catch (...) {
        try { status.error = "legacy MME startup failed"; LogMessage(status.error); } catch (...) {}
    }
    return safeToContinue;
}
}
