#pragma once
#include "../../include/mikumikustudio/win32_file_path.hpp"
#ifndef MMS_FACADE_COMPAT_STANDALONE
#include "legacy_main_data_binding.hpp"
#endif
#include "legacy_crypt_hash_spoof.hpp"
#include "legacy_mcp_bridge.hpp"
#include "../legacy_adapter/facade_compat_hooks.hpp"
#include <windows.h>
#include <Psapi.h>
#include <winver.h>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace mikumikustudio::plugins {
class LegacyImportRewrite;
class LegacyMainDataBinding;

namespace detail {
inline bool HasPathSeparator(LPCWSTR name) noexcept {
    return std::wcschr(name, L'\\') != nullptr || std::wcschr(name, L'/') != nullptr;
}
inline bool HasPathSeparator(LPCSTR name) noexcept {
    return std::strchr(name, '\\') != nullptr || std::strchr(name, '/') != nullptr;
}
inline bool EqualsIgnoreCase(LPCWSTR a, LPCWSTR b) noexcept {
    return _wcsicmp(a, b) == 0;
}
inline bool EqualsIgnoreCase(LPCSTR a, LPCSTR b) noexcept {
    return _stricmp(a, b) == 0;
}
inline bool BuiltinMmeFacadeLoaded() noexcept {
    const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
    return facade != nullptr && ::GetProcAddress(facade, "MMSInitializeBuiltinMme") != nullptr;
}
inline HMODULE AcquireLoadedFacade() noexcept {
    const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
    if (!facade) return nullptr;
    HMODULE handle = nullptr;
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                              reinterpret_cast<LPCWSTR>(facade), &handle))
        return nullptr;
    return handle;
}
inline bool IsDataOnlyLoad(DWORD flags) noexcept {
    return (flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE |
                     LOAD_LIBRARY_AS_IMAGE_RESOURCE)) != 0;
}
inline std::wstring LowerPath(std::wstring value) {
    for (auto& ch : value) {
        if (ch == L'/') ch = L'\\';
        else ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return value;
}
inline std::wstring ModulePathLower(HMODULE module) {
    std::wstring buf(32768, L'\0');
    const DWORD n = ::GetModuleFileNameW(module, buf.data(), static_cast<DWORD>(buf.size()));
    if (!n || n >= buf.size()) return {};
    buf.resize(n);
    // LegacyLoadDirectory may use an 8.3 alias for the cache while the
    // executable uses the full path. Compare the same spelling for both.
    if (buf.find(L'~') != std::wstring::npos) {
        std::wstring expanded(32768, L'\0');
        const auto count = ::GetLongPathNameW(buf.c_str(), expanded.data(), DWORD(expanded.size()));
        if (count && count < expanded.size()) {
            expanded.resize(count);
            buf.swap(expanded);
        }
    }
    return LowerPath(win32_file_path::Ordinary(std::move(buf)).native());
}
inline bool IsUnderLegacyModuleTree(HMODULE module) noexcept {
    try {
        if (!module || module == ::GetModuleHandleW(nullptr) ||
            module == ::GetModuleHandleW(L"MMDFacade.dll") ||
            module == ::GetModuleHandleW(L"MMHack.dll"))
            return false;
        static const std::vector<std::wstring> prefixes = [] {
            std::vector<std::wstring> out;
            std::wstring exe = ModulePathLower(nullptr);
            const auto slash = exe.find_last_of(L'\\');
            if (slash != std::wstring::npos) {
                const std::wstring root = exe.substr(0, slash + 1);
                out.push_back(root);
            }
            std::wstring temp(32768, L'\0');
            const DWORD tlen = ::GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
            if (tlen > 0 && tlen < temp.size()) {
                temp.resize(tlen);
                if (temp.find(L'~') != std::wstring::npos) {
                    std::wstring expanded(32768, L'\0');
                    const DWORD count = ::GetLongPathNameW(temp.c_str(), expanded.data(), static_cast<DWORD>(expanded.size()));
                    if (count && count < expanded.size()) {
                        expanded.resize(count);
                        temp.swap(expanded);
                    }
                }
                std::wstring norm = LowerPath(win32_file_path::Ordinary(std::move(temp)).native());
                if (!norm.empty() && norm.back() != L'\\') norm.push_back(L'\\');
                if (!norm.empty()) out.push_back(std::move(norm));
            }
            return out;
        }();
        if (prefixes.empty()) return false;
        const std::wstring path = ModulePathLower(module);
        for (const auto& prefix : prefixes) {
            if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0)
                return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}
inline bool IsUnderPluginsRoot(HMODULE module) noexcept {
    return IsUnderLegacyModuleTree(module);
}
}  // namespace detail

inline bool ShouldRedirectLegacyModuleW(LPCWSTR name, bool facadeLoaded, bool builtinMme,
                                        bool externalHackLoaded, bool redirectProvider) noexcept {
    if (!name || !*name || !facadeLoaded || detail::HasPathSeparator(name)) return false;
    if (redirectProvider &&
        (detail::EqualsIgnoreCase(name, L"MMDPlugin.dll") ||
         detail::EqualsIgnoreCase(name, L"MMDPlugin")))
        return true;
    if (detail::EqualsIgnoreCase(name, L"MikuMikuDance.exe") ||
        detail::EqualsIgnoreCase(name, L"MikuMikuDance"))
        return true;
    if (builtinMme && !externalHackLoaded &&
        (detail::EqualsIgnoreCase(name, L"MMHack.dll") ||
         detail::EqualsIgnoreCase(name, L"MMHack")))
        return true;
    return false;
}

inline bool ShouldRedirectLegacyModuleA(LPCSTR name, bool facadeLoaded, bool builtinMme,
                                        bool externalHackLoaded, bool redirectProvider) noexcept {
    if (!name || !*name || !facadeLoaded || detail::HasPathSeparator(name)) return false;
    if (redirectProvider &&
        (detail::EqualsIgnoreCase(name, "MMDPlugin.dll") ||
         detail::EqualsIgnoreCase(name, "MMDPlugin")))
        return true;
    if (detail::EqualsIgnoreCase(name, "MikuMikuDance.exe") ||
        detail::EqualsIgnoreCase(name, "MikuMikuDance"))
        return true;
    if (builtinMme && !externalHackLoaded &&
        (detail::EqualsIgnoreCase(name, "MMHack.dll") ||
         detail::EqualsIgnoreCase(name, "MMHack")))
        return true;
    return false;
}

inline LPCWSTR RedirectLegacyModuleNameW(LPCWSTR name, bool redirectProvider = true) noexcept {
    if (!name || !*name || detail::HasPathSeparator(name)) return name;
    const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
    if (!facade) return name;
    const bool builtinMme = ::GetProcAddress(facade, "MMSInitializeBuiltinMme") != nullptr;
    const bool externalHack = ::GetModuleHandleW(L"MMHack.dll") != nullptr;
    return ShouldRedirectLegacyModuleW(name, true, builtinMme, externalHack, redirectProvider)
        ? L"MMDFacade.dll" : name;
}

inline LPCSTR RedirectLegacyModuleNameA(LPCSTR name, bool redirectProvider = true) noexcept {
    if (!name || !*name || detail::HasPathSeparator(name)) return name;
    const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
    if (!facade) return name;
    const bool builtinMme = ::GetProcAddress(facade, "MMSInitializeBuiltinMme") != nullptr;
    const bool externalHack = ::GetModuleHandleW(L"MMHack.dll") != nullptr;
    return ShouldRedirectLegacyModuleA(name, true, builtinMme, externalHack, redirectProvider)
        ? "MMDFacade.dll" : name;
}

inline bool IsMMHackModuleNameW(LPCWSTR name) noexcept {
    return name && *name && !detail::HasPathSeparator(name) &&
           (detail::EqualsIgnoreCase(name, L"MMHack.dll") ||
            detail::EqualsIgnoreCase(name, L"MMHack"));
}

inline bool IsMMHackModuleNameA(LPCSTR name) noexcept {
    return name && *name && !detail::HasPathSeparator(name) &&
           (detail::EqualsIgnoreCase(name, "MMHack.dll") ||
            detail::EqualsIgnoreCase(name, "MMHack"));
}

inline HMODULE HackAliasHandle(HMODULE facade) noexcept {
    return facade ? reinterpret_cast<HMODULE>(reinterpret_cast<std::uintptr_t>(facade) | std::uintptr_t{1}) : nullptr;
}

inline HMODULE UnwrapHackAliasHandle(HMODULE module) noexcept {
    return reinterpret_cast<HMODULE>(reinterpret_cast<std::uintptr_t>(module) & ~std::uintptr_t{1});
}

inline bool IsHackAliasHandle(HMODULE module) noexcept {
    if (!module || (reinterpret_cast<std::uintptr_t>(module) & std::uintptr_t{1}) == 0) return false;
    const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
    return facade != nullptr && UnwrapHackAliasHandle(module) == facade;
}

inline std::uintptr_t MapMMHackOrdinal(std::uintptr_t ordinal) noexcept {
    if ((ordinal >= 1 && ordinal <= 22) || ordinal == 24 || ordinal == 25) return ordinal + 100;
    return ordinal;
}

inline bool IsHackAliasRedirectW(LPCWSTR name) noexcept {
    if (!IsMMHackModuleNameW(name)) return false;
    return detail::BuiltinMmeFacadeLoaded() && ::GetModuleHandleW(L"MMHack.dll") == nullptr;
}

inline bool IsHackAliasRedirectA(LPCSTR name) noexcept {
    if (!IsMMHackModuleNameA(name)) return false;
    return detail::BuiltinMmeFacadeLoaded() && ::GetModuleHandleW(L"MMHack.dll") == nullptr;
}

inline HMODULE WINAPI LegacyGetModuleHandleW(LPCWSTR name) noexcept {
    if (IsHackAliasRedirectW(name)) return HackAliasHandle(::GetModuleHandleW(L"MMDFacade.dll"));
    return ::GetModuleHandleW(RedirectLegacyModuleNameW(name, true));
}

inline HMODULE WINAPI LegacyGetModuleHandleA(LPCSTR name) noexcept {
    if (IsHackAliasRedirectA(name)) return HackAliasHandle(::GetModuleHandleW(L"MMDFacade.dll"));
    return ::GetModuleHandleA(RedirectLegacyModuleNameA(name, true));
}

inline BOOL WINAPI LegacyGetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE* out) noexcept {
    if (!(flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) && name) {
        if (IsHackAliasRedirectW(name)) {
            if (!out) { ::SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
            const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
            if (!facade) return FALSE;
            if (flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT) {
                *out = HackAliasHandle(facade);
                return TRUE;
            }
            HMODULE acquired = nullptr;
            if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                      reinterpret_cast<LPCWSTR>(facade), &acquired))
                return FALSE;
            *out = HackAliasHandle(acquired);
            return TRUE;
        }
        name = RedirectLegacyModuleNameW(name, true);
    }
    return ::GetModuleHandleExW(flags, name, out);
}

inline BOOL WINAPI LegacyGetModuleHandleExA(DWORD flags, LPCSTR name, HMODULE* out) noexcept {
    if (!(flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) && name) {
        if (IsHackAliasRedirectA(name)) {
            if (!out) { ::SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
            const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
            if (!facade) return FALSE;
            if (flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT) {
                *out = HackAliasHandle(facade);
                return TRUE;
            }
            HMODULE acquired = nullptr;
            if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                      reinterpret_cast<LPCWSTR>(facade), &acquired))
                return FALSE;
            *out = HackAliasHandle(acquired);
            return TRUE;
        }
        name = RedirectLegacyModuleNameA(name, true);
    }
    return ::GetModuleHandleExA(flags, name, out);
}

using LegacyExportFailureObserver = void(*)(const void*, HMODULE, LPCSTR, DWORD) noexcept;
inline thread_local LegacyExportFailureObserver legacyExportFailureObserver = nullptr;

inline bool IsLegacyHostExpLookup(LPCSTR procName) noexcept {
    const auto raw = reinterpret_cast<std::uintptr_t>(procName);
    if (!raw) return false;
    if ((raw >> 16) == 0) return raw >= 1 && raw <= 37;
    return std::strncmp(procName, "Exp", 3) == 0;
}

inline BOOL __cdecl HostBridgeQueryAnchor(HMODULE module, MmsFacadeAnchorInfoV1* out) noexcept {
    if (!out) return FALSE;
    LegacyAnchorInfo info{};
    if (!QueryLegacyAnchor(module, info)) return FALSE;
    out->base = info.base;
    out->sizeOfImage = info.sizeOfImage;
    out->entryRva = info.entryRva;
    out->version = info.version;
    return TRUE;
}

inline BOOL __cdecl HostBridgeQueryAnchorByAddress(const void* address, MmsFacadeAnchorInfoV1* out) noexcept {
    if (!out) return FALSE;
    LegacyAnchorInfo info{};
    if (!QueryLegacyAnchorByAddress(address, info)) return FALSE;
    out->base = info.base;
    out->sizeOfImage = info.sizeOfImage;
    out->entryRva = info.entryRva;
    out->version = info.version;
    return TRUE;
}

inline void __cdecl HostBridgeReportExportFailure(const void* retAddr, HMODULE module, LPCSTR procName, DWORD error) noexcept {
    static thread_local bool reporting = false;
    if (legacyExportFailureObserver && !reporting) {
        reporting = true;
        legacyExportFailureObserver(retAddr, module, procName, error);
        reporting = false;
    }
}

inline bool QueryLoadedFacadeCompatHooks(MmsFacadeCompatHooksV1& out) noexcept {
#ifdef MMS_FACADE_COMPAT_STANDALONE
    (void)out;
    return false;
#else
    const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll");
    if (!facade) return false;
    if (const auto setBridge = reinterpret_cast<MMSFacadeSetHostBridgeV1Fn>(
            ::GetProcAddress(facade, "MMSFacadeSetHostBridgeV1"))) {
        MmsFacadeHostBridgeV1 bridge{};
        bridge.size = sizeof(bridge);
        bridge.queryVersionForCaller = &QueryLegacyVersionForCaller;
        bridge.queryActiveVersion = &QueryActiveLegacyVersion;
        bridge.queryAnchor = &HostBridgeQueryAnchor;
        bridge.queryAnchorByAddress = &HostBridgeQueryAnchorByAddress;
        bridge.reportExportFailure = &HostBridgeReportExportFailure;
        setBridge(&bridge);
    }
    const auto query = reinterpret_cast<MMSFacadeQueryCompatHooksV1Fn>(
        ::GetProcAddress(facade, "MMSFacadeQueryCompatHooksV1"));
    if (!query) return false;
    out = {};
    out.size = sizeof(out);
    return query(&out) != FALSE;
#endif
}

__declspec(noinline) inline FARPROC WINAPI LegacyGetProcAddress(HMODULE module, LPCSTR procName) noexcept {
    const bool alias = IsHackAliasHandle(module);
    const auto raw = reinterpret_cast<std::uintptr_t>(procName);
    const auto lookup = alias && raw && (raw >> 16) == 0
        ? reinterpret_cast<LPCSTR>(MapMMHackOrdinal(raw)) : procName;
    auto result = ::GetProcAddress(alias ? UnwrapHackAliasHandle(module) : module, lookup);
    if (!result && !alias && IsLegacyHostExpLookup(procName)) {
        LegacyAnchorInfo anchor{};
        if (module == ::GetModuleHandleW(nullptr) || QueryLegacyAnchor(module, anchor)) {
            if (const HMODULE facade = ::GetModuleHandleW(L"MMDFacade.dll"))
                result = ::GetProcAddress(facade, procName);
        }
    }
    if (result) {
#ifdef MMS_FACADE_COMPAT_STANDALONE
        if (FARPROC replacement = detail::LegacyCryptExportReplacement(result))
            return replacement;
#else
        MmsFacadeCompatHooksV1 facadeHooks{};
        if (QueryLoadedFacadeCompatHooks(facadeHooks) && facadeHooks.cryptExportReplacement) {
            if (FARPROC replacement = facadeHooks.cryptExportReplacement(result))
                return replacement;
        } else if (FARPROC replacement = detail::LegacyCryptExportReplacement(result)) {
            return replacement;
        }
#endif
    }
    if (!result) {
        const DWORD error = ::GetLastError();
        // Report the caller's original request, including unshifted MMHack
        // ordinals. Diagnostics may themselves perform module lookups.
#ifdef MMS_FACADE_COMPAT_STANDALONE
        FacadeReportExportFailure(_ReturnAddress(), module, procName, error);
#else
        static thread_local bool reporting = false;
        if (legacyExportFailureObserver && !reporting) {
            reporting = true;
            legacyExportFailureObserver(_ReturnAddress(), module, procName, error);
            reporting = false;
        }
#endif
        ::SetLastError(error);
    }
    return result;
}

template<class Rewrite = LegacyImportRewrite>
inline void BindLegacyModuleLookups(HMODULE module, bool bindHandles,
                                    std::vector<std::unique_ptr<Rewrite>>& routes);

using LegacyDynamicModuleObserver = std::shared_ptr<LegacyMainDataBinding>(*)(HMODULE) noexcept;
inline LegacyDynamicModuleObserver& DynamicModuleObserverSlot() noexcept {
    // The scene owner and its registry belong to the host UI thread.
    static thread_local LegacyDynamicModuleObserver slot = nullptr;
    return slot;
}
inline void SetLegacyDynamicModuleObserver(LegacyDynamicModuleObserver observer) noexcept {
    DynamicModuleObserverSlot() = observer;
}

namespace detail {
template<class Rewrite>
struct DynamicModuleRoutes {
    struct Entry {
        std::size_t refs = 1;
        std::shared_ptr<LegacyMainDataBinding> scene;
        std::vector<std::unique_ptr<Rewrite>> routes;
    };
    std::mutex mutex;
    std::map<HMODULE, Entry> entries;
    std::map<HMODULE, std::size_t> external;
    static DynamicModuleRoutes& Instance() {
        static auto* instance = new DynamicModuleRoutes();
        return *instance;
    }
    void MarkExternal(HMODULE module) noexcept {
        if (!module) return;
        try {
            const std::lock_guard<std::mutex> lock(mutex);
            ++external[module];
        } catch (...) {
        }
    }
    void UnmarkExternal(HMODULE module) noexcept {
        if (!module) return;
        const std::lock_guard<std::mutex> lock(mutex);
        auto it = external.find(module);
        if (it != external.end() && --it->second == 0) external.erase(it);
    }
    void Track(HMODULE module) noexcept {
        if (!IsUnderPluginsRoot(module)) return;
        try {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                if (external.count(module)) return;
                auto it = entries.find(module);
                if (it != entries.end()) {
                    ++it->second.refs;
                    return;
                }
            }
            Entry entry;
            if (auto observer = DynamicModuleObserverSlot()) entry.scene = observer(module);
            const std::lock_guard<std::mutex> lock(mutex);
            if (external.count(module)) return;
            auto it = entries.find(module);
            if (it != entries.end()) {
                ++it->second.refs;
                return;
            }
            BindLegacyModuleLookups<Rewrite>(module, !entry.scene, entry.routes);
            if (entry.scene || !entry.routes.empty()) entries.emplace(module, std::move(entry));
        } catch (...) {
        }
    }
    void Release(HMODULE module) noexcept {
        if (!module) return;
        // Release the binding's module reference and the lookup routes
        // outside the registry lock, before the caller's final FreeLibrary.
        Entry retired;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            auto it = entries.find(module);
            if (it == entries.end()) return;
            if (--it->second.refs > 0) return;
            retired = std::move(it->second);
            entries.erase(it);
        }
    }
};
}  // namespace detail

template<class Rewrite = LegacyImportRewrite>
inline HMODULE WINAPI LegacyLoadLibraryW(LPCWSTR name) noexcept {
    if (IsHackAliasRedirectW(name)) return HackAliasHandle(detail::AcquireLoadedFacade());
    if (name && RedirectLegacyModuleNameW(name, true) != name)
        return detail::AcquireLoadedFacade();
    const HMODULE loaded = ::LoadLibraryW(name);
    if (loaded) detail::DynamicModuleRoutes<Rewrite>::Instance().Track(loaded);
    return loaded;
}

template<class Rewrite = LegacyImportRewrite>
inline HMODULE WINAPI LegacyLoadLibraryA(LPCSTR name) noexcept {
    if (IsHackAliasRedirectA(name)) return HackAliasHandle(detail::AcquireLoadedFacade());
    if (name && RedirectLegacyModuleNameA(name, true) != name)
        return detail::AcquireLoadedFacade();
    const HMODULE loaded = ::LoadLibraryA(name);
    if (loaded) detail::DynamicModuleRoutes<Rewrite>::Instance().Track(loaded);
    return loaded;
}

template<class Rewrite = LegacyImportRewrite>
inline HMODULE WINAPI LegacyLoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags) noexcept {
    if (!file && !detail::IsDataOnlyLoad(flags) && name) {
        if (IsHackAliasRedirectW(name)) return HackAliasHandle(detail::AcquireLoadedFacade());
        if (RedirectLegacyModuleNameW(name, true) != name) return detail::AcquireLoadedFacade();
    }
    const HMODULE loaded = ::LoadLibraryExW(name, file, flags);
    if (loaded && !detail::IsDataOnlyLoad(flags))
        detail::DynamicModuleRoutes<Rewrite>::Instance().Track(loaded);
    return loaded;
}

template<class Rewrite = LegacyImportRewrite>
inline HMODULE WINAPI LegacyLoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags) noexcept {
    if (!file && !detail::IsDataOnlyLoad(flags) && name) {
        if (IsHackAliasRedirectA(name)) return HackAliasHandle(detail::AcquireLoadedFacade());
        if (RedirectLegacyModuleNameA(name, true) != name) return detail::AcquireLoadedFacade();
    }
    const HMODULE loaded = ::LoadLibraryExA(name, file, flags);
    if (loaded && !detail::IsDataOnlyLoad(flags))
        detail::DynamicModuleRoutes<Rewrite>::Instance().Track(loaded);
    return loaded;
}

template<class Rewrite = LegacyImportRewrite>
inline BOOL WINAPI LegacyFreeLibrary(HMODULE module) noexcept {
    if (IsHackAliasHandle(module)) return ::FreeLibrary(UnwrapHackAliasHandle(module));
    detail::DynamicModuleRoutes<Rewrite>::Instance().Release(module);
    return ::FreeLibrary(module);
}

inline constexpr const char* legacyLoaderLibraries[] = {
    "kernel32.dll", "kernelbase.dll",
    "api-ms-win-core-libraryloader-l1-1-0.dll", "api-ms-win-core-libraryloader-l1-2-0.dll",
};
inline constexpr const char* legacyPsapiLibraries[] = {
    "psapi.dll", "kernel32.dll", "kernelbase.dll",
    "api-ms-win-core-psapi-l1-1-0.dll",
};
inline constexpr const char* legacyMemoryLibraries[] = {
    "kernel32.dll", "kernelbase.dll",
    "api-ms-win-core-memory-l1-1-0.dll",
};
inline constexpr const char* legacyVersionLibraries[] = {
    "version.dll", "api-ms-win-core-version-l1-1-0.dll",
};
inline constexpr const char* legacyCryptLibraries[] = {
    "advapi32.dll", "cryptbase.dll",
};
inline constexpr const char* legacyBcryptLibraries[] = {
    "bcrypt.dll", "bcryptprimitives.dll",
};
inline constexpr const char* legacyProcessLibraries[] = {
    "kernel32.dll", "kernelbase.dll",
    "api-ms-win-core-processthreads-l1-1-0.dll",
    "api-ms-win-core-processthreads-l1-1-2.dll",
};
inline constexpr const char* legacyUserLibraries[] = {
    "user32.dll",
};

namespace detail {
inline std::wstring LegacyLogicalHostPathW() {
    std::wstring exe(32768, L'\0');
    const DWORD n = ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!n || n >= exe.size()) return L"MikuMikuDance.exe";
    exe.resize(n);
    const auto slash = exe.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"MikuMikuDance.exe";
    return exe.substr(0, slash + 1) + L"MikuMikuDance.exe";
}
inline std::string LegacyWideToAnsi(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int bytes = ::WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()),
                                            nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string out(bytes, '\0');
    ::WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()),
                          out.data(), bytes, nullptr, nullptr);
    return out;
}
inline DWORD CopyLegacyStringW(const std::wstring& value, LPWSTR out, DWORD cap) noexcept {
    if (!out || cap == 0) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    const std::size_t n = (std::min)(value.size(), static_cast<std::size_t>(cap - 1));
    std::wmemcpy(out, value.data(), n);
    out[n] = L'\0';
    if (n != value.size()) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return cap; }
    return static_cast<DWORD>(n);
}
inline DWORD CopyLegacyStringA(const std::string& value, LPSTR out, DWORD cap) noexcept {
    if (!out || cap == 0) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    const std::size_t n = (std::min)(value.size(), static_cast<std::size_t>(cap - 1));
    std::memcpy(out, value.data(), n);
    out[n] = '\0';
    if (n != value.size()) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return cap; }
    return static_cast<DWORD>(n);
}
inline bool IsLogicalHostExePathW(LPCWSTR path) noexcept {
    if (!path || !*path) return false;
    if (EqualsIgnoreCase(path, L"MikuMikuDance.exe")) return true;
    try { return EqualsIgnoreCase(path, LegacyLogicalHostPathW().c_str()); }
    catch (...) { return false; }
}
inline bool IsLogicalHostExePathA(LPCSTR path) noexcept {
    if (!path || !*path) return false;
    if (EqualsIgnoreCase(path, "MikuMikuDance.exe")) return true;
    try { return EqualsIgnoreCase(path, LegacyWideToAnsi(LegacyLogicalHostPathW()).c_str()); }
    catch (...) { return false; }
}
struct SyntheticVersionBlock {
    static constexpr DWORD kMagic = 0x4D4D4456u; // 'MMDV'
    DWORD magic = kMagic;
    DWORD versionMinor = 32;
    VS_FIXEDFILEINFO info{};
};
inline void FillSyntheticVersionBlock(SyntheticVersionBlock& block, double mmdVersion) noexcept {
    const DWORD minor = mmdVersion < 9.30 ? 26u : 32u;
    block.magic = SyntheticVersionBlock::kMagic;
    block.versionMinor = minor;
    block.info = {};
    block.info.dwSignature = VS_FFI_SIGNATURE;
    block.info.dwStrucVersion = VS_FFI_STRUCVERSION;
    block.info.dwFileVersionMS = MAKELONG(minor, 9);
    block.info.dwFileVersionLS = MAKELONG(0, 0);
    block.info.dwProductVersionMS = MAKELONG(minor, 9);
    block.info.dwProductVersionLS = MAKELONG(0, 0);
    block.info.dwFileFlagsMask = VS_FFI_FILEFLAGSMASK;
    block.info.dwFileOS = VOS_NT_WINDOWS32;
    block.info.dwFileType = VFT_APP;
}
inline double ActiveLegacyVersionDouble() noexcept {
    return QueryActiveLegacyVersion();
}
inline HMODULE LegacyVersionDll() noexcept {
    static const HMODULE mod = ::LoadLibraryW(L"version.dll");
    return mod;
}
inline DWORD WINAPI NativeGetFileVersionInfoSizeW(LPCWSTR path, LPDWORD handle) noexcept {
    using Fn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoSizeW") : nullptr);
    return fn ? fn(path, handle) : 0;
}
inline DWORD WINAPI NativeGetFileVersionInfoSizeA(LPCSTR path, LPDWORD handle) noexcept {
    using Fn = DWORD(WINAPI*)(LPCSTR, LPDWORD);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoSizeA") : nullptr);
    return fn ? fn(path, handle) : 0;
}
inline BOOL WINAPI NativeGetFileVersionInfoW(LPCWSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    using Fn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoW") : nullptr);
    return fn ? fn(path, handle, len, data) : FALSE;
}
inline BOOL WINAPI NativeGetFileVersionInfoA(LPCSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    using Fn = BOOL(WINAPI*)(LPCSTR, DWORD, DWORD, LPVOID);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoA") : nullptr);
    return fn ? fn(path, handle, len, data) : FALSE;
}
inline DWORD WINAPI NativeGetFileVersionInfoSizeExW(DWORD flags, LPCWSTR path, LPDWORD handle) noexcept {
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPDWORD);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoSizeExW") : nullptr);
    return fn ? fn(flags, path, handle) : 0;
}
inline DWORD WINAPI NativeGetFileVersionInfoSizeExA(DWORD flags, LPCSTR path, LPDWORD handle) noexcept {
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPDWORD);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoSizeExA") : nullptr);
    return fn ? fn(flags, path, handle) : 0;
}
inline BOOL WINAPI NativeGetFileVersionInfoExW(DWORD flags, LPCWSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    using Fn = BOOL(WINAPI*)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoExW") : nullptr);
    return fn ? fn(flags, path, handle, len, data) : FALSE;
}
inline BOOL WINAPI NativeGetFileVersionInfoExA(DWORD flags, LPCSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    using Fn = BOOL(WINAPI*)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "GetFileVersionInfoExA") : nullptr);
    return fn ? fn(flags, path, handle, len, data) : FALSE;
}
inline BOOL WINAPI NativeVerQueryValueW(LPCVOID block, LPCWSTR subBlock, LPVOID* buffer, PUINT len) noexcept {
    using Fn = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "VerQueryValueW") : nullptr);
    return fn ? fn(block, subBlock, buffer, len) : FALSE;
}
inline BOOL WINAPI NativeVerQueryValueA(LPCVOID block, LPCSTR subBlock, LPVOID* buffer, PUINT len) noexcept {
    using Fn = BOOL(WINAPI*)(LPCVOID, LPCSTR, LPVOID*, PUINT);
    static const auto fn = reinterpret_cast<Fn>(LegacyVersionDll() ? ::GetProcAddress(LegacyVersionDll(), "VerQueryValueA") : nullptr);
    return fn ? fn(block, subBlock, buffer, len) : FALSE;
}
}  // namespace detail

// Per-module forwarding for scene-view anchors without spoofing GetModuleFileName(NULL).
inline DWORD WINAPI LegacyGetModuleFileNameW(HMODULE module, LPWSTR output, DWORD capacity) noexcept {
    LegacyAnchorInfo anchor{};
    if (QueryLegacyAnchor(module, anchor)) {
        try { return detail::CopyLegacyStringW(detail::LegacyLogicalHostPathW(), output, capacity); }
        catch (...) { ::SetLastError(ERROR_OUTOFMEMORY); return 0; }
    }
    return ::GetModuleFileNameW(module, output, capacity);
}
inline DWORD WINAPI LegacyGetModuleFileNameA(HMODULE module, LPSTR output, DWORD capacity) noexcept {
    LegacyAnchorInfo anchor{};
    if (QueryLegacyAnchor(module, anchor)) {
        try { return detail::CopyLegacyStringA(detail::LegacyWideToAnsi(detail::LegacyLogicalHostPathW()), output, capacity); }
        catch (...) { ::SetLastError(ERROR_OUTOFMEMORY); return 0; }
    }
    return ::GetModuleFileNameA(module, output, capacity);
}
inline BOOL WINAPI LegacyGetModuleInformation(HANDLE process, HMODULE module, LPMODULEINFO info, DWORD cb) noexcept {
    LegacyAnchorInfo anchor{};
    if (process == ::GetCurrentProcess() && QueryLegacyAnchor(module, anchor)) {
        if (!info || cb < sizeof(MODULEINFO)) { ::SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
        info->lpBaseOfDll = anchor.base;
        info->SizeOfImage = static_cast<DWORD>(anchor.sizeOfImage);
        info->EntryPoint = reinterpret_cast<unsigned char*>(anchor.base) + anchor.entryRva;
        return TRUE;
    }
    return ::GetModuleInformation(process, module, info, cb);
}
inline DWORD WINAPI LegacyGetModuleBaseNameW(HANDLE process, HMODULE module, LPWSTR out, DWORD cap) noexcept {
    LegacyAnchorInfo anchor{};
    if (process == ::GetCurrentProcess() && QueryLegacyAnchor(module, anchor))
        return detail::CopyLegacyStringW(L"MikuMikuDance.exe", out, cap);
    return ::GetModuleBaseNameW(process, module, out, cap);
}
inline DWORD WINAPI LegacyGetModuleBaseNameA(HANDLE process, HMODULE module, LPSTR out, DWORD cap) noexcept {
    LegacyAnchorInfo anchor{};
    if (process == ::GetCurrentProcess() && QueryLegacyAnchor(module, anchor))
        return detail::CopyLegacyStringA("MikuMikuDance.exe", out, cap);
    return ::GetModuleBaseNameA(process, module, out, cap);
}
inline DWORD WINAPI LegacyGetModuleFileNameExW(HANDLE process, HMODULE module, LPWSTR out, DWORD cap) noexcept {
    LegacyAnchorInfo anchor{};
    if (process == ::GetCurrentProcess() && QueryLegacyAnchor(module, anchor)) {
        try { return detail::CopyLegacyStringW(detail::LegacyLogicalHostPathW(), out, cap); }
        catch (...) { ::SetLastError(ERROR_OUTOFMEMORY); return 0; }
    }
    return ::GetModuleFileNameExW(process, module, out, cap);
}
inline DWORD WINAPI LegacyGetModuleFileNameExA(HANDLE process, HMODULE module, LPSTR out, DWORD cap) noexcept {
    LegacyAnchorInfo anchor{};
    if (process == ::GetCurrentProcess() && QueryLegacyAnchor(module, anchor)) {
        try { return detail::CopyLegacyStringA(detail::LegacyWideToAnsi(detail::LegacyLogicalHostPathW()), out, cap); }
        catch (...) { ::SetLastError(ERROR_OUTOFMEMORY); return 0; }
    }
    return ::GetModuleFileNameExA(process, module, out, cap);
}
inline SIZE_T WINAPI LegacyVirtualQuery(LPCVOID address, PMEMORY_BASIC_INFORMATION mbi, SIZE_T length) noexcept {
    const SIZE_T result = ::VirtualQuery(address, mbi, length);
    if (result && mbi) {
        LegacyAnchorInfo anchor{};
        if (QueryLegacyAnchorByAddress(address, anchor)) {
            mbi->AllocationBase = anchor.base;
            mbi->Type = MEM_IMAGE;
        }
    }
    return result;
}
inline SIZE_T WINAPI LegacyVirtualQueryEx(HANDLE process, LPCVOID address, PMEMORY_BASIC_INFORMATION mbi, SIZE_T length) noexcept {
    const SIZE_T result = ::VirtualQueryEx(process, address, mbi, length);
    if (result && mbi && process == ::GetCurrentProcess()) {
        LegacyAnchorInfo anchor{};
        if (QueryLegacyAnchorByAddress(address, anchor)) {
            mbi->AllocationBase = anchor.base;
            mbi->Type = MEM_IMAGE;
        }
    }
    return result;
}
inline DWORD WINAPI LegacyGetFileVersionInfoSizeW(LPCWSTR path, LPDWORD handle) noexcept {
    if (detail::IsLogicalHostExePathW(path)) {
        if (handle) *handle = 0;
        return sizeof(detail::SyntheticVersionBlock);
    }
    return detail::NativeGetFileVersionInfoSizeW(path, handle);
}
inline DWORD WINAPI LegacyGetFileVersionInfoSizeA(LPCSTR path, LPDWORD handle) noexcept {
    if (detail::IsLogicalHostExePathA(path)) {
        if (handle) *handle = 0;
        return sizeof(detail::SyntheticVersionBlock);
    }
    return detail::NativeGetFileVersionInfoSizeA(path, handle);
}
inline DWORD WINAPI LegacyGetFileVersionInfoSizeExW(DWORD flags, LPCWSTR path, LPDWORD handle) noexcept {
    if (detail::IsLogicalHostExePathW(path)) {
        if (handle) *handle = 0;
        return sizeof(detail::SyntheticVersionBlock);
    }
    return detail::NativeGetFileVersionInfoSizeExW(flags, path, handle);
}
inline DWORD WINAPI LegacyGetFileVersionInfoSizeExA(DWORD flags, LPCSTR path, LPDWORD handle) noexcept {
    if (detail::IsLogicalHostExePathA(path)) {
        if (handle) *handle = 0;
        return sizeof(detail::SyntheticVersionBlock);
    }
    return detail::NativeGetFileVersionInfoSizeExA(flags, path, handle);
}
inline BOOL WINAPI LegacyGetFileVersionInfoW(LPCWSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    if (detail::IsLogicalHostExePathW(path)) {
        if (!data || len < sizeof(detail::SyntheticVersionBlock)) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        detail::FillSyntheticVersionBlock(*static_cast<detail::SyntheticVersionBlock*>(data),
                                          QueryLegacyVersionForCaller(_ReturnAddress()));
        return TRUE;
    }
    return detail::NativeGetFileVersionInfoW(path, handle, len, data);
}
inline BOOL WINAPI LegacyGetFileVersionInfoA(LPCSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    if (detail::IsLogicalHostExePathA(path)) {
        if (!data || len < sizeof(detail::SyntheticVersionBlock)) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        detail::FillSyntheticVersionBlock(*static_cast<detail::SyntheticVersionBlock*>(data),
                                          QueryLegacyVersionForCaller(_ReturnAddress()));
        return TRUE;
    }
    return detail::NativeGetFileVersionInfoA(path, handle, len, data);
}
inline BOOL WINAPI LegacyGetFileVersionInfoExW(DWORD flags, LPCWSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    if (detail::IsLogicalHostExePathW(path)) {
        if (!data || len < sizeof(detail::SyntheticVersionBlock)) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        detail::FillSyntheticVersionBlock(*static_cast<detail::SyntheticVersionBlock*>(data),
                                          QueryLegacyVersionForCaller(_ReturnAddress()));
        return TRUE;
    }
    return detail::NativeGetFileVersionInfoExW(flags, path, handle, len, data);
}
inline BOOL WINAPI LegacyGetFileVersionInfoExA(DWORD flags, LPCSTR path, DWORD handle, DWORD len, LPVOID data) noexcept {
    if (detail::IsLogicalHostExePathA(path)) {
        if (!data || len < sizeof(detail::SyntheticVersionBlock)) { ::SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        detail::FillSyntheticVersionBlock(*static_cast<detail::SyntheticVersionBlock*>(data),
                                          QueryLegacyVersionForCaller(_ReturnAddress()));
        return TRUE;
    }
    return detail::NativeGetFileVersionInfoExA(flags, path, handle, len, data);
}
inline BOOL WINAPI LegacyVerQueryValueW(LPCVOID block, LPCWSTR subBlock, LPVOID* buffer, PUINT len) noexcept {
    if (block && static_cast<const detail::SyntheticVersionBlock*>(block)->magic == detail::SyntheticVersionBlock::kMagic) {
        if (!buffer || !len) return FALSE;
        if (!subBlock || !*subBlock || std::wcscmp(subBlock, L"\\") == 0) {
            *buffer = const_cast<VS_FIXEDFILEINFO*>(&static_cast<const detail::SyntheticVersionBlock*>(block)->info);
            *len = sizeof(VS_FIXEDFILEINFO);
            return TRUE;
        }
        return FALSE;
    }
    return detail::NativeVerQueryValueW(block, subBlock, buffer, len);
}
inline BOOL WINAPI LegacyVerQueryValueA(LPCVOID block, LPCSTR subBlock, LPVOID* buffer, PUINT len) noexcept {
    if (block && static_cast<const detail::SyntheticVersionBlock*>(block)->magic == detail::SyntheticVersionBlock::kMagic) {
        if (!buffer || !len) return FALSE;
        if (!subBlock || !*subBlock || std::strcmp(subBlock, "\\") == 0) {
            *buffer = const_cast<VS_FIXEDFILEINFO*>(&static_cast<const detail::SyntheticVersionBlock*>(block)->info);
            *len = sizeof(VS_FIXEDFILEINFO);
            return TRUE;
        }
        return FALSE;
    }
    return detail::NativeVerQueryValueA(block, subBlock, buffer, len);
}

inline bool IsLegacyHostMainWindow(HWND hwnd) noexcept {
    if (!hwnd) return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ::GetCurrentProcessId()) return false;
    wchar_t cls[64]{};
    const int n = ::GetClassNameW(hwnd, cls, 64);
    return n > 0 && std::wcscmp(cls, L"Polygon Movie Maker") == 0;
}

inline int WINAPI LegacyGetWindowTextW(HWND hwnd, LPWSTR out, int maxCount) noexcept {
    const int len = ::GetWindowTextW(hwnd, out, maxCount);
    if (len >= 14 && out && maxCount > 14 && IsLegacyHostMainWindow(hwnd) &&
        std::wcsncmp(out, L"MikuMikuStudio", 14) == 0) {
        std::wmemcpy(out, L"MikuMikuDance", 13);
        std::wmemmove(out + 13, out + 14, static_cast<std::size_t>(len - 14) + 1);
        return len - 1;
    }
    return len;
}

inline int WINAPI LegacyGetWindowTextA(HWND hwnd, LPSTR out, int maxCount) noexcept {
    const int len = ::GetWindowTextA(hwnd, out, maxCount);
    if (len >= 14 && out && maxCount > 14 && IsLegacyHostMainWindow(hwnd) &&
        std::strncmp(out, "MikuMikuStudio", 14) == 0) {
        std::memcpy(out, "MikuMikuDance", 13);
        std::memmove(out + 13, out + 14, static_cast<std::size_t>(len - 14) + 1);
        return len - 1;
    }
    return len;
}

inline HWND WINAPI LegacyFindWindowW(LPCWSTR className, LPCWSTR windowName) noexcept {
    HWND found = ::FindWindowW(className, windowName);
    if (found || !windowName) return found;
    const bool classMatches = !className ||
        (reinterpret_cast<std::uintptr_t>(className) > 0xFFFF &&
         _wcsicmp(className, L"Polygon Movie Maker") == 0);
    if (classMatches && std::wcsncmp(windowName, L"MikuMikuDance", 13) == 0) {
        std::wstring translated = L"MikuMikuStudio";
        translated += (windowName + 13);
        found = ::FindWindowW(className, translated.c_str());
    }
    return found;
}

inline HWND WINAPI LegacyFindWindowA(LPCSTR className, LPCSTR windowName) noexcept {
    HWND found = ::FindWindowA(className, windowName);
    if (found || !windowName) return found;
    const bool classMatches = !className ||
        (reinterpret_cast<std::uintptr_t>(className) > 0xFFFF &&
         _stricmp(className, "Polygon Movie Maker") == 0);
    if (classMatches && std::strncmp(windowName, "MikuMikuDance", 13) == 0) {
        std::string translated = "MikuMikuStudio";
        translated += (windowName + 13);
        found = ::FindWindowA(className, translated.c_str());
    }
    return found;
}

template<class Rewrite>
inline void BindLegacyLookup(HMODULE module, const char* library, const char* name, void* address,
                             std::vector<std::unique_ptr<Rewrite>>& routes) {
    auto route = std::make_unique<Rewrite>(std::vector<HMODULE>{module}, library, name, address);
    if (!route->SlotCount()) return;
    if (!route->Install()) throw std::runtime_error("cannot bind legacy module lookup");
    routes.push_back(std::move(route));
}

// LegacyMainDataBinding takes both imports together. Keep them under one
// owner even when the module also has permanent LoadLibrary/GetProcAddress routes.
template<class Rewrite>
inline void BindLegacyModuleHandles(HMODULE module, std::vector<std::unique_ptr<Rewrite>>& routes) {
    MmsFacadeCompatHooksV1 facadeHooks{};
    const bool hasFacadeHooks = QueryLoadedFacadeCompatHooks(facadeHooks);
    for (const auto* library : legacyLoaderLibraries) {
        BindLegacyLookup(module, library, "GetModuleHandleW",
            hasFacadeHooks && facadeHooks.getModuleHandleW ? facadeHooks.getModuleHandleW : reinterpret_cast<void*>(&LegacyGetModuleHandleW), routes);
        BindLegacyLookup(module, library, "GetModuleHandleA",
            hasFacadeHooks && facadeHooks.getModuleHandleA ? facadeHooks.getModuleHandleA : reinterpret_cast<void*>(&LegacyGetModuleHandleA), routes);
    }
}

template<class Rewrite>
inline void BindLegacyModuleLookups(HMODULE module, bool bindHandles,
                                    std::vector<std::unique_ptr<Rewrite>>& routes) {
    if (!module) return;
    if (bindHandles) BindLegacyModuleHandles(module, routes);
    MmsFacadeCompatHooksV1 facadeHooks{};
    const bool hasFacadeHooks = QueryLoadedFacadeCompatHooks(facadeHooks);
    const auto pick = [&](void* facadeFn, auto fallbackFn) -> void* {
        return (hasFacadeHooks && facadeFn) ? facadeFn : reinterpret_cast<void*>(fallbackFn);
    };
    const auto add = [&](const char* library, const char* name, auto address) {
        BindLegacyLookup(module, library, name, reinterpret_cast<void*>(address), routes);
    };
    for (const auto* library : legacyLoaderLibraries) {
        add(library, "GetModuleHandleExW", pick(facadeHooks.getModuleHandleExW, &LegacyGetModuleHandleExW));
        add(library, "GetModuleHandleExA", pick(facadeHooks.getModuleHandleExA, &LegacyGetModuleHandleExA));
        add(library, "GetModuleFileNameW", pick(facadeHooks.getModuleFileNameW, &LegacyGetModuleFileNameW));
        add(library, "GetModuleFileNameA", pick(facadeHooks.getModuleFileNameA, &LegacyGetModuleFileNameA));
        add(library, "LoadLibraryW", &LegacyLoadLibraryW<Rewrite>);
        add(library, "LoadLibraryA", &LegacyLoadLibraryA<Rewrite>);
        add(library, "LoadLibraryExW", &LegacyLoadLibraryExW<Rewrite>);
        add(library, "LoadLibraryExA", &LegacyLoadLibraryExA<Rewrite>);
        add(library, "GetProcAddress", pick(facadeHooks.getProcAddress, &LegacyGetProcAddress));
        add(library, "FreeLibrary", &LegacyFreeLibrary<Rewrite>);
    }
    for (const auto* library : legacyPsapiLibraries) {
        add(library, "GetModuleInformation", pick(facadeHooks.getModuleInformation, &LegacyGetModuleInformation));
        add(library, "K32GetModuleInformation", pick(facadeHooks.getModuleInformation, &LegacyGetModuleInformation));
        add(library, "GetModuleBaseNameW", pick(facadeHooks.getModuleBaseNameW, &LegacyGetModuleBaseNameW));
        add(library, "K32GetModuleBaseNameW", pick(facadeHooks.getModuleBaseNameW, &LegacyGetModuleBaseNameW));
        add(library, "GetModuleBaseNameA", pick(facadeHooks.getModuleBaseNameA, &LegacyGetModuleBaseNameA));
        add(library, "K32GetModuleBaseNameA", pick(facadeHooks.getModuleBaseNameA, &LegacyGetModuleBaseNameA));
        add(library, "GetModuleFileNameExW", pick(facadeHooks.getModuleFileNameExW, &LegacyGetModuleFileNameExW));
        add(library, "K32GetModuleFileNameExW", pick(facadeHooks.getModuleFileNameExW, &LegacyGetModuleFileNameExW));
        add(library, "GetModuleFileNameExA", pick(facadeHooks.getModuleFileNameExA, &LegacyGetModuleFileNameExA));
        add(library, "K32GetModuleFileNameExA", pick(facadeHooks.getModuleFileNameExA, &LegacyGetModuleFileNameExA));
    }
    for (const auto* library : legacyMemoryLibraries) {
        add(library, "VirtualQuery", pick(facadeHooks.virtualQuery, &LegacyVirtualQuery));
        add(library, "VirtualQueryEx", pick(facadeHooks.virtualQueryEx, &LegacyVirtualQueryEx));
    }
    for (const auto* library : legacyVersionLibraries) {
        add(library, "GetFileVersionInfoSizeW", pick(facadeHooks.getFileVersionInfoSizeW, &LegacyGetFileVersionInfoSizeW));
        add(library, "GetFileVersionInfoSizeA", pick(facadeHooks.getFileVersionInfoSizeA, &LegacyGetFileVersionInfoSizeA));
        add(library, "GetFileVersionInfoSizeExW", pick(facadeHooks.getFileVersionInfoSizeExW, &LegacyGetFileVersionInfoSizeExW));
        add(library, "GetFileVersionInfoSizeExA", pick(facadeHooks.getFileVersionInfoSizeExA, &LegacyGetFileVersionInfoSizeExA));
        add(library, "GetFileVersionInfoW", pick(facadeHooks.getFileVersionInfoW, &LegacyGetFileVersionInfoW));
        add(library, "GetFileVersionInfoA", pick(facadeHooks.getFileVersionInfoA, &LegacyGetFileVersionInfoA));
        add(library, "GetFileVersionInfoExW", pick(facadeHooks.getFileVersionInfoExW, &LegacyGetFileVersionInfoExW));
        add(library, "GetFileVersionInfoExA", pick(facadeHooks.getFileVersionInfoExA, &LegacyGetFileVersionInfoExA));
        add(library, "VerQueryValueW", pick(facadeHooks.verQueryValueW, &LegacyVerQueryValueW));
        add(library, "VerQueryValueA", pick(facadeHooks.verQueryValueA, &LegacyVerQueryValueA));
    }
    for (const auto* library : legacyCryptLibraries) {
        add(library, "CryptCreateHash", pick(facadeHooks.cryptCreateHash, &LegacyCryptCreateHash));
        add(library, "CryptHashData", pick(facadeHooks.cryptHashData, &LegacyCryptHashData));
        add(library, "CryptGetHashParam", pick(facadeHooks.cryptGetHashParam, &LegacyCryptGetHashParam));
        add(library, "CryptDestroyHash", pick(facadeHooks.cryptDestroyHash, &LegacyCryptDestroyHash));
    }
    for (const auto* library : legacyBcryptLibraries) {
        add(library, "BCryptOpenAlgorithmProvider", pick(facadeHooks.bcryptOpenAlgorithmProvider, &LegacyBCryptOpenAlgorithmProvider));
        add(library, "BCryptCloseAlgorithmProvider", pick(facadeHooks.bcryptCloseAlgorithmProvider, &LegacyBCryptCloseAlgorithmProvider));
        add(library, "BCryptCreateHash", pick(facadeHooks.bcryptCreateHash, &LegacyBCryptCreateHash));
        add(library, "BCryptHashData", pick(facadeHooks.bcryptHashData, &LegacyBCryptHashData));
        add(library, "BCryptFinishHash", pick(facadeHooks.bcryptFinishHash, &LegacyBCryptFinishHash));
        add(library, "BCryptDestroyHash", pick(facadeHooks.bcryptDestroyHash, &LegacyBCryptDestroyHash));
        add(library, "BCryptHash", pick(facadeHooks.bcryptHash, &LegacyBCryptHash));
    }
    for (const auto* library : legacyProcessLibraries) {
        add(library, "CreateProcessW", pick(facadeHooks.createProcessW, &LegacyCreateProcessW));
        add(library, "CreateProcessA", pick(facadeHooks.createProcessA, &LegacyCreateProcessA));
    }
    for (const auto* library : legacyUserLibraries) {
        add(library, "GetWindowTextW", pick(facadeHooks.getWindowTextW, &LegacyGetWindowTextW));
        add(library, "GetWindowTextA", pick(facadeHooks.getWindowTextA, &LegacyGetWindowTextA));
        add(library, "FindWindowW", pick(facadeHooks.findWindowW, &LegacyFindWindowW));
        add(library, "FindWindowA", pick(facadeHooks.findWindowA, &LegacyFindWindowA));
    }
}
}  // namespace mikumikustudio::plugins
