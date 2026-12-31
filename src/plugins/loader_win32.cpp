#include "loader_win32.hpp"
#include "legacy_factory.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include "mikumikustudio/legacy_path_encoding.hpp"
#include <bcrypt.h>
#include <fstream>
#include <set>
#include <string_view>
#include <psapi.h>

namespace mikumikustudio::plugins {
namespace {
class Pe {
    std::string bytes_;
    IMAGE_NT_HEADERS64 nt_{};
    std::vector<IMAGE_SECTION_HEADER> sections_;
    template<class T> T Read(size_t offset) const {
        if (offset > bytes_.size() || sizeof(T) > bytes_.size() - offset) throw std::invalid_argument("truncated PE");
        T result; std::memcpy(&result, bytes_.data() + offset, sizeof(T)); return result;
    }
    size_t Offset(uint32_t rva, size_t size) const {
        if (rva < nt_.OptionalHeader.SizeOfHeaders && rva <= bytes_.size() && size <= bytes_.size() - rva) return rva;
        for (const auto& s : sections_) if (rva >= s.VirtualAddress && uint64_t(rva) - s.VirtualAddress < s.SizeOfRawData) {
            size_t delta = rva - s.VirtualAddress; uint64_t offset = uint64_t(s.PointerToRawData) + delta;
            if (size <= s.SizeOfRawData - delta && offset <= bytes_.size() && size <= bytes_.size() - offset) return size_t(offset);
        }
        throw std::invalid_argument("invalid PE RVA");
    }
    std::string Name(uint32_t rva) const {
        std::string name;
        for (unsigned i = 0; i < 260; ++i) {
            if (rva > UINT32_MAX - i) break;
            char c = bytes_[Offset(rva + i, 1)]; if (!c) {
                if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name.find("..") != std::string::npos) break;
                for (char& ch : name) { if (static_cast<unsigned char>(ch) > 127 || ch < 32) throw std::invalid_argument("non-ASCII DLL import"); if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A'; }
                return name;
            }
            name += c;
        }
        throw std::invalid_argument("invalid DLL import name");
    }
    int CompareExportName(uint32_t rva, std::string_view name) const {
        for (size_t i = 0; i <= name.size(); ++i) {
            if (i > UINT32_MAX - rva) throw std::invalid_argument("export name overflow");
            const auto actual = static_cast<unsigned char>(bytes_[Offset(rva + static_cast<uint32_t>(i), 1)]);
            const auto expected = i < name.size() ? static_cast<unsigned char>(name[i]) : 0;
            if (actual != expected) return actual < expected ? -1 : 1;
        }
        return 0;
    }
public:
    explicit Pe(const fs::path& file): bytes_(ReadFile(win32_file_path::Extended(file), 256u * 1024u * 1024u)) {
        auto dos = Read<IMAGE_DOS_HEADER>(0); if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0) throw std::invalid_argument("invalid DOS header");
        nt_ = Read<IMAGE_NT_HEADERS64>(size_t(dos.e_lfanew));
        if (nt_.Signature != IMAGE_NT_SIGNATURE || nt_.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt_.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || !(nt_.FileHeader.Characteristics & IMAGE_FILE_DLL) ||
            nt_.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) || nt_.OptionalHeader.NumberOfRvaAndSizes < 14 ||
            nt_.FileHeader.NumberOfSections > 96) throw std::invalid_argument("expected valid x64 DLL");
        const size_t base = size_t(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt_.FileHeader.SizeOfOptionalHeader;
        for (unsigned i = 0; i < nt_.FileHeader.NumberOfSections; ++i) sections_.push_back(Read<IMAGE_SECTION_HEADER>(base + i * sizeof(IMAGE_SECTION_HEADER)));
    }
    bool HasDirectExport(std::string_view name, bool* declared = nullptr) const {
        if (declared) *declared = false;
        const auto dir = nt_.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY))
            return false;
        const auto table = Read<IMAGE_EXPORT_DIRECTORY>(Offset(dir.VirtualAddress, sizeof(IMAGE_EXPORT_DIRECTORY)));
        if (!table.NumberOfNames || !table.NumberOfFunctions || !table.AddressOfNames ||
            !table.AddressOfNameOrdinals || !table.AddressOfFunctions)
            return false;
        const auto names = Offset(table.AddressOfNames, size_t(table.NumberOfNames) * sizeof(DWORD));
        const auto ordinals = Offset(table.AddressOfNameOrdinals, size_t(table.NumberOfNames) * sizeof(WORD));
        const auto functions = Offset(table.AddressOfFunctions, size_t(table.NumberOfFunctions) * sizeof(DWORD));
            uint32_t begin = 0, end = table.NumberOfNames;
            while (begin < end) {
                const auto index = begin + (end - begin) / 2;
                const auto nameRva = Read<DWORD>(names + size_t(index) * sizeof(DWORD));
                const auto order = CompareExportName(nameRva, name);
                if (order < 0) begin = index + 1;
                else if (order > 0) end = index;
                else {
                    if (declared) *declared = true;
                    const auto ordinal = Read<WORD>(ordinals + size_t(index) * sizeof(WORD));
                    if (ordinal >= table.NumberOfFunctions) return false;
                    const auto entry = Read<DWORD>(functions + size_t(ordinal) * sizeof(DWORD));
                    // An RVA in the export directory names a forwarded symbol.
                    if (!entry || (entry >= dir.VirtualAddress && entry - dir.VirtualAddress < dir.Size))
                        return false;
                    Offset(entry, 1);
                    return std::any_of(sections_.begin(), sections_.end(), [entry](const auto& section) {
                        return (section.Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
                            entry >= section.VirtualAddress && entry - section.VirtualAddress < section.SizeOfRawData;
                    });
                }
            }
            return false;
    }
    std::set<std::string> LegacyExports() const {
        std::set<std::string> result;
        for (const auto* name : {"version", "create1", "destroy1", "create2", "destroy2", "create3",
                "create4", "destroy4", "createArray3", "destroyArray3", "createArray4", "destroyArray4"})
            if (HasDirectExport(name)) result.insert(name);
        // Avoid probing every callback on ordinary dependency DLLs. A
        // complete bridge must have both of these model-specific exports.
        if (HasDirectExport("OnCreateModel") || HasDirectExport("OnDeleteModel"))
            for (const auto* name : LegacyMmeCallbacks)
                if (HasDirectExport(name)) result.insert(name);
        // Only a genuinely absent destroy3 allows process ownership.
        bool declared = false;
        if (HasDirectExport("destroy3", &declared)) result.insert("destroy3");
        else if (declared && result.count("create3"))
            throw std::invalid_argument("legacy MMDPlugin missing direct export destroy3");
        return result;
    }
    void VerifyLegacyObserverExports(unsigned abi, bool observerAbi4 = false, bool automatic = false) const {
        const auto exports = LegacyExports();
        if (automatic) {
            if (!exports.count("version")) throw std::invalid_argument("legacy plugin missing direct export version");
            if (HasUsableLegacyFactory(exports)) return;
            throw std::invalid_argument("legacy plugin has no matching direct create/destroy exports");
        }
        if (abi < 1 || abi > 4) throw std::invalid_argument("unsupported legacy MMDPlugin ABI");
        const auto factory = SelectLegacyFactory(exports, abi);
        for (const auto* name : {"version", factory.create, factory.destroy}) {
            if (name && !exports.count(name))
                throw std::invalid_argument(std::string("legacy MMDPlugin missing direct export ") + name);
        }
        if (abi == 4 && !observerAbi4)
            throw std::invalid_argument("unsupported ABI 4 artifact: expected window_observer_v4");
    }
    PeInfo Info() const {
        PeInfo result; result.subsystemMajor = nt_.OptionalHeader.MajorSubsystemVersion; result.subsystemMinor = nt_.OptionalHeader.MinorSubsystemVersion;
        for (const unsigned directory : {IMAGE_DIRECTORY_ENTRY_IMPORT, IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT}) {
            auto d = nt_.OptionalHeader.DataDirectory[directory]; if (!d.VirtualAddress && !d.Size) continue;
            const unsigned stride = directory == IMAGE_DIRECTORY_ENTRY_IMPORT ? sizeof(IMAGE_IMPORT_DESCRIPTOR) : 32;
            if (!d.VirtualAddress || d.Size < stride || d.Size > 1024 * 1024) throw std::invalid_argument("invalid import directory");
            bool terminated = false;
            for (uint32_t n = 0; n <= d.Size - stride; n += stride) {
                if (d.VirtualAddress > UINT32_MAX - n) throw std::invalid_argument("import overflow");
                size_t off = Offset(d.VirtualAddress + n, stride); uint32_t name;
                if (directory == IMAGE_DIRECTORY_ENTRY_IMPORT) {
                    auto desc = Read<IMAGE_IMPORT_DESCRIPTOR>(off); name = desc.Name;
                    if (!name) { if (desc.FirstThunk || desc.OriginalFirstThunk) throw std::invalid_argument("invalid import terminator"); terminated = true; break; }
                } else {
                    auto attr = Read<uint32_t>(off); name = Read<uint32_t>(off + 4);
                    if (!name) { terminated = true; break; } if (attr != 1) throw std::invalid_argument("delay import must use RVAs");
                }
                result.imports.push_back(Name(name));
            }
            if (!terminated) throw std::invalid_argument("unterminated import table");
        }
        std::sort(result.imports.begin(), result.imports.end()); result.imports.erase(std::unique(result.imports.begin(), result.imports.end()), result.imports.end()); return result;
    }
};
fs::path ModulePath(HMODULE module) {
    std::wstring value(32768, 0); const DWORD n = GetModuleFileNameW(module, value.data(), DWORD(value.size()));
    if (!n || n >= value.size()) throw std::runtime_error("cannot identify loaded module");
    value.resize(n);
    return win32_file_path::Ordinary(std::move(value));
}
bool ApiSet(const std::string& s) { return s.rfind("api-ms-", 0) == 0 || s.rfind("ext-ms-", 0) == 0; }
fs::path DefaultSystemImport(const fs::path& system, const std::wstring& name) {
    // If the host process already loaded this DLL from a verified Windows
    // servicing directory (System32 or WinSxS, e.g. ComCtl32 v6 / GdiPlus via
    // the process default activation context), bind to that exact path instead
    // of mapping the legacy System32 v5 copy.
    const auto windows = system.parent_path();
    const auto store = windows / L"WinSxS";
    if (const auto loaded = GetModuleHandleW(name.c_str())) {
        const auto path = ModulePath(loaded);
        if (SamePath(path.filename(), name) &&
            (SamePath(path.parent_path(), system) || SamePath(path.parent_path().parent_path(), store))) {
            return PackageFile(path.parent_path(), Utf8(path.filename().native()));
        }
    }
    // A null context from FindActCtxSectionString denotes the system-compatible
    // default context. QueryActCtx(NULL) instead queries the process default.
    // Map resources only: obtain the OS-selected path without running DLL code.
    struct Mapping { HMODULE value; ~Mapping() { if (value) FreeLibrary(value); } } image{
        LoadLibraryExW((system / name).c_str(), nullptr,
            LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE)};
    if (!image.value) throw std::invalid_argument("cannot map system DLL binding: " + Utf8(name));
    wchar_t mapped[32768]{}, windowsPath[32768]{};
    const auto base = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(image.value) & ~uintptr_t(3));
    const auto count = K32GetMappedFileNameW(GetCurrentProcess(), base, mapped, 32768);
    const auto mappingError = count ? ERROR_SUCCESS : GetLastError();
    if (!count || count >= 32768)
        throw std::invalid_argument("cannot identify system DLL mapping: " + Utf8(name) +
            " (mapped path error " + std::to_string(mappingError) + ")");

    // Compare the mapped image against the actual Windows directory in the
    // same NT namespace. Restricted processes can open this directory even
    // when they cannot query the drive's DOS device mapping.
    const auto directory = CreateFileW(windows.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (directory == INVALID_HANDLE_VALUE)
        throw std::invalid_argument("cannot open Windows directory: " + std::to_string(GetLastError()));
    const auto length = GetFinalPathNameByHandleW(directory, windowsPath, 32768, VOLUME_NAME_NT);
    const auto pathError = length ? ERROR_SUCCESS : GetLastError();
    CloseHandle(directory);
    if (!length || length >= 32768)
        throw std::invalid_argument("cannot identify Windows directory for " + Utf8(name) +
            " (directory path error " + std::to_string(pathError) + ")");
    const std::wstring prefix(windowsPath, length), resolved(mapped, count);
    if (resolved.size() <= prefix.size() || resolved[prefix.size()] != L'\\' ||
        Lower(resolved.substr(0, prefix.size())) != Lower(prefix))
        throw std::invalid_argument("system DLL mapping is outside the Windows directory");
    const fs::path path = windows / resolved.substr(prefix.size() + 1);
    if (!SamePath(path.parent_path(), system) && !SamePath(path.parent_path().parent_path(), store))
        throw std::invalid_argument("system DLL mapping is outside Windows servicing directories");
    return PackageFile(path.parent_path(), Utf8(path.filename().native()));
}
fs::path SystemImport(const fs::path& system, const std::wstring& name) {
    ACTCTX_SECTION_KEYED_DATA section{sizeof(section)};
    if (!FindActCtxSectionStringW(FIND_ACTCTX_SECTION_KEY_RETURN_HACTCTX, nullptr,
            ACTIVATION_CONTEXT_SECTION_DLL_REDIRECTION, name.c_str(), &section))
        return system / name;
    if (!section.hActCtx) return DefaultSystemImport(system, name);
    struct Context {
        HANDLE value;
        ~Context() { if (value) ReleaseActCtx(value); }
    } context{section.hActCtx};
    SIZE_T needed = 0;
    ULONG assembly = section.ulAssemblyRosterIndex;
    QueryActCtxW(0, context.value, &assembly, AssemblyDetailedInformationInActivationContext,
        nullptr, 0, &needed);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed < sizeof(ACTIVATION_CONTEXT_ASSEMBLY_DETAILED_INFORMATION) || needed > 1024 * 1024)
        throw std::invalid_argument("cannot inspect system activation-context binding: " + Utf8(name));
    std::vector<unsigned char> storage(needed);
    if (!QueryActCtxW(0, context.value, &assembly, AssemblyDetailedInformationInActivationContext,
            storage.data(), storage.size(), &needed))
        throw std::invalid_argument("cannot resolve system activation-context binding: " + Utf8(name));
    const auto& info = *reinterpret_cast<const ACTIVATION_CONTEXT_ASSEMBLY_DETAILED_INFORMATION*>(storage.data());
    wchar_t windows[32768]{};
    const auto length = GetWindowsDirectoryW(windows, 32768);
    if (!length || length >= 32768 || !info.lpAssemblyDirectoryName || !info.lpAssemblyManifestPath)
        throw std::invalid_argument("invalid system activation-context assembly");
    const auto store = fs::path(windows) / L"WinSxS";
    fs::path directory(info.lpAssemblyDirectoryName);
    if (!directory.is_absolute()) directory = store / directory;
    directory = directory.lexically_normal();
    // Accept only the exact Windows-serviced assembly selected by the active
    // context. A package-local manifest or arbitrary same-name DLL is not one.
    const auto expectedManifest = store / L"Manifests" / (directory.filename().native() + L".manifest");
    if (!SamePath(directory.parent_path(), store) ||
        !SamePath(info.lpAssemblyManifestPath, expectedManifest))
        throw std::invalid_argument("non-system activation-context DLL redirection: " + Utf8(name) +
            " directory=" + Utf8(directory.native()) + " manifest=" + Utf8(info.lpAssemblyManifestPath));
    PackageFile(expectedManifest.parent_path(), Utf8(expectedManifest.filename().native()));
    return PackageFile(directory, Utf8(name));
}
}
PeInfo InspectPe(const fs::path& file) { return Pe(file).Info(); }
bool HasNativeFactory(const fs::path& file) { return Pe(file).HasDirectExport("MMSPluginGetApi"); }
std::set<std::string> InspectLegacyExports(const fs::path& file) {
    return Pe(file).LegacyExports();
}
Version WindowsVersion() {
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*); auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW v{sizeof(v)}; if (!fn || fn(&v) != 0) throw std::runtime_error("cannot query Windows version"); return {v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber};
}
std::string Sha256(const fs::path& path) {
    struct Hash {
        BCRYPT_ALG_HANDLE algorithm = nullptr; BCRYPT_HASH_HANDLE hash = nullptr;
        std::vector<unsigned char> object;
        ~Hash() { if (hash) BCryptDestroyHash(hash); if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0); }
    } state;
    if (BCryptOpenAlgorithmProvider(&state.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) throw std::runtime_error("SHA-256 provider");
    DWORD size = 0, copied = 0;
    if (BCryptGetProperty(state.algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&size), sizeof(size), &copied, 0) < 0) throw std::runtime_error("SHA-256 object size");
    state.object.resize(size);
    if (BCryptCreateHash(state.algorithm, &state.hash, state.object.data(), size, nullptr, 0, 0) < 0) throw std::runtime_error("SHA-256 create");
    std::ifstream input(fs::path(win32_file_path::Extended(path)), std::ios::binary);
    if (!input) throw std::runtime_error("hash open failed");
    char buffer[65536]; while (input.read(buffer, sizeof(buffer)) || input.gcount())
        if (BCryptHashData(state.hash, reinterpret_cast<PUCHAR>(buffer), ULONG(input.gcount()), 0) < 0) throw std::runtime_error("SHA-256 update");
    if (!input.eof()) throw std::runtime_error("hash read failed");
    unsigned char digest[32]; if (BCryptFinishHash(state.hash, digest, sizeof(digest), 0) < 0) throw std::runtime_error("SHA-256 finish");
    constexpr char hex[] = "0123456789abcdef"; std::string out; for (unsigned char b : digest) { out += hex[b >> 4]; out += hex[b & 15]; } return out;
}
void LoadedPackage::Pin() noexcept {
    for (const auto& module : modules) if (module->handle) {
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(module->handle), &pinned);
    }
}
fs::path LegacyLoadDirectory(const fs::path& directory) {
    // Old clients can inspect loaded paths before the source mappings exist.
    // Keep the original DLL leaf and the full cache identity for all storage.
    const auto original = win32_file_path::Extended(directory);
    std::wstring alias;
    if (legacy_path_encoding::ShortDirectory(original, alias)) {
        auto shorter = win32_file_path::Ordinary(alias);
        std::error_code error;
        if (shorter.native().size() < directory.native().size() &&
            fs::equivalent(original, alias, error)) return shorter;
    }
    return directory;
}

NativeLoader::NativeLoader(bool forceFallback) {
    safeSearch_ = !forceFallback && GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory") != nullptr;
    wchar_t system[32768]; UINT n = GetSystemDirectoryW(system, 32768);
    if (!n || n >= 32768) throw std::runtime_error("cannot locate system directory"); system_ = std::wstring(system, n);
}
LoadedPackage NativeLoader::Load(const Manifest& manifest, const Log& log, const fs::path& legacyMmdProvider,
        const fs::path& legacyFacade) {
    if (manifest.kind == Manifest::Kind::LegacyMme) throw std::invalid_argument("legacy MME is loaded only during graphics startup");
    const bool legacyMmd = manifest.kind == Manifest::Kind::LegacyMmdPlugin;
    const bool hasProvider = !legacyMmdProvider.empty();
    if (!legacyMmd && hasProvider) throw std::invalid_argument("legacy MMDPlugin provider mismatch");
    if (WindowsVersion() < manifest.minWindows) throw std::invalid_argument("minimum Windows version is not met");
    std::map<std::wstring, fs::path> declared;
    for (auto path : manifest.nativeDependencies) if (!declared.emplace(Lower(path.filename().native()), path).second) throw std::invalid_argument("duplicate native DLL basename");
    if (!declared.emplace(Lower(manifest.entry.filename().native()), manifest.entry).second) throw std::invalid_argument("entry basename collision");
    if (legacyMmd && ((!manifest.nativeDependencies.empty() && manifest.legacyProfile != "mmd_plugin_auto") ||
        declared.count(L"mmdplugin.dll")))
        throw std::invalid_argument("invalid legacy MMDPlugin dependency");
    if (hasProvider && (Lower(legacyMmdProvider.filename().native()) != L"mmdplugin.dll" ||
        !declared.emplace(L"mmdplugin.dll", legacyMmdProvider).second))
        throw std::invalid_argument("invalid legacy MMDPlugin provider or dependency");
    if (!legacyFacade.empty() && (!legacyMmd || Lower(legacyFacade.filename().native()) != L"mmdfacade.dll" ||
            !declared.emplace(L"mmdfacade.dll", legacyFacade).second))
        throw std::invalid_argument("invalid legacy MMDPlugin facade");
    auto verifyPath = [&](const fs::path& path) {
        if (legacyMmd && path == legacyMmdProvider)
            PackageFile(path.parent_path(), "MMDPlugin.dll");
        else if (!legacyFacade.empty() && path == legacyFacade)
            PackageFile(path.parent_path(), "MMDFacade.dll");
        else if (legacyMmd && !SamePath(path.parent_path(), manifest.package) && !manifest.legacyDependencyPackage.empty())
            PackageFile(manifest.legacyDependencyPackage, Utf8(path.lexically_relative(manifest.legacyDependencyPackage).native()));
        else
            PackageFile(manifest.package, Utf8(path.lexically_relative(manifest.package).native()));
    };
    struct Files {
        std::vector<HANDLE> values;
        ~Files() { for (HANDLE h : values) CloseHandle(h); }
    } locked;
    locked.values.reserve(declared.size());
    for (const auto& [name, path] : declared) {
        verifyPath(path);
        HANDLE h = CreateFileW(win32_file_path::Extended(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot hold plugin binary for verification: " + Utf8(path.native()));
        locked.values.push_back(h);
    }
    if (legacyMmd && Sha256(manifest.entry) != manifest.legacyEntrySha256)
        throw std::invalid_argument("legacy MMDPlugin entry SHA-256 mismatch");
    std::map<std::wstring, unsigned> state;
    std::vector<fs::path> order; std::set<fs::path> systems;
    std::function<void(const fs::path&)> visit = [&](const fs::path& path) {
        const auto key = Lower(path.filename().native()); auto& status = state[key];
        if (status == 1) throw std::invalid_argument("native DLL dependency cycle"); if (status == 2) return; status = 1;
        // Repeat the no-junction check immediately before inspecting any code.
        verifyPath(path);
        const Pe pe(path);
        if (legacyMmd && path == legacyMmdProvider &&
            (!pe.HasDirectExport("getHWND") || !pe.HasDirectExport("createWM_APP_ID") ||
             !pe.HasDirectExport("MMSClearLegacyHookBinders")))
            throw std::invalid_argument("MMDPlugin.dll is not the MMS compatibility provider; install the matching host component");
        if (!legacyFacade.empty() && path == legacyFacade &&
            (!pe.HasDirectExport("ExpGetPmdNum") || !pe.HasDirectExport("getHWND") ||
             !pe.HasDirectExport("MMSRegisterLegacyEffectOwner")))
            throw std::invalid_argument("MMDFacade.dll must match this MMS build");
        if (legacyMmd && path == manifest.entry && manifest.legacyProfile != "dll_entry") pe.VerifyLegacyObserverExports(manifest.major,
            manifest.legacyProfile == "window_observer_v4", manifest.legacyProfile == "mmd_plugin_auto");
        for (const auto& imported : pe.Info().imports) {
            if (legacyMmd && !hasProvider && imported == "mmdplugin.dll")
                throw MissingLegacyMmdProvider{};
            auto w = Wide(imported); auto dep = declared.find(Lower(w));
            if (dep != declared.end()) { visit(dep->second); continue; }
            if (ApiSet(imported)) {
                if (!safeSearch_) throw std::invalid_argument("API-set import needs safe system search on this Windows installation");
                continue;
            }
            auto system = SystemImport(system_, w);
            if (!fs::is_regular_file(system)) throw std::invalid_argument("undeclared non-system dependency: " + imported);
            if (auto loaded = GetModuleHandleW(w.c_str()); loaded && !SamePath(ModulePath(loaded), system))
                throw std::invalid_argument("system DLL basename differs from Windows binding: " + imported);
            systems.insert(system);
        }
        status = 2; order.push_back(path);
    };
    if (hasProvider) visit(legacyMmdProvider);
    if (!legacyFacade.empty()) visit(legacyFacade);
    visit(manifest.entry);
    for (const auto& path : manifest.nativeDependencies) visit(path);
    LoadedPackage result;
    const auto loadDirectory = legacyMmd && !manifest.legacyDependencyPackage.empty()
        ? LegacyLoadDirectory(manifest.package) : fs::path{};
    auto load = [&](const fs::path& path, bool system) {
        const auto key = Lower(path.filename().native()); auto hash = Sha256(path);
        if (auto previous = modules_[key].lock()) {
            if (previous->hash != hash) throw std::invalid_argument("loaded DLL basename/content conflict: " + Utf8(key));
            result.modules.push_back(previous); return previous->handle;
        }
        const auto alias = !system && !loadDirectory.empty() && SamePath(path.parent_path(), manifest.package)
            ? loadDirectory / path.filename() : fs::path{};
        const auto& loadPath = alias.empty() ? path : alias;
        if (auto present = GetModuleHandleW(path.filename().c_str())) {
            auto actual = ModulePath(present);
            if (!SamePath(actual, loadPath)) throw std::invalid_argument("DLL basename already loaded from another path: " + Utf8(actual.native()));
        }
        auto module = std::make_shared<LoadedModule>(); module->path = path; module->hash = hash;
        DWORD flags = safeSearch_ ? (system ? LOAD_LIBRARY_SEARCH_SYSTEM32 : LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32) : LOAD_WITH_ALTERED_SEARCH_PATH;
        module->handle = LoadLibraryExW(loadPath.c_str(), nullptr, flags);
        if (!module->handle) {
            DWORD error = GetLastError();
            // The loader can report a length error even if the DLL itself fits MAX_PATH.
            if (error == ERROR_FILENAME_EXCED_RANGE) {
                const auto extended = win32_file_path::Extended(loadPath);
                module->handle = LoadLibraryExW(extended.c_str(), nullptr, flags);
                if (!module->handle) error = GetLastError();
            }
            if (!module->handle)
                throw std::runtime_error("LoadLibraryEx failed " + std::to_string(error) + ": " + Utf8(path.native()));
        }
        if (!SamePath(ModulePath(module->handle), loadPath)) throw std::runtime_error("loaded module path differs from preflight");
        if (Sha256(path) != hash) throw std::runtime_error("DLL changed while loading");
        result.modules.push_back(module); modules_[key] = module;
        if (log && !system) log(manifest.id + " loaded " + Utf8(path.native()) + " sha256=" + hash);
        return module->handle;
    };
    // Even the Win7 fallback resolves imported system modules absolutely before
    // invoking the legacy loader. It never changes the process search directory.
    for (const auto& p : systems) load(p, true);
    for (const auto& p : order) { auto h = load(p, false); if (SamePath(p, manifest.entry)) result.entry = h; }
    return result;
}
}
