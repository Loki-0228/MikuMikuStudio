#pragma once
#include "../../include/mikumikustudio/win32_file_path.hpp"
#include <windows.h>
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
            if (slash == std::wstring::npos) return out;
            const std::wstring root = exe.substr(0, slash + 1);
            out.push_back(root + L"plugins\\");
            out.push_back(root + L"cache\\e\\");
            out.push_back(root + L"cache\\m\\");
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

__declspec(noinline) inline FARPROC WINAPI LegacyGetProcAddress(HMODULE module, LPCSTR procName) noexcept {
    const bool alias = IsHackAliasHandle(module);
    const auto raw = reinterpret_cast<std::uintptr_t>(procName);
    const auto lookup = alias && raw && (raw >> 16) == 0
        ? reinterpret_cast<LPCSTR>(MapMMHackOrdinal(raw)) : procName;
    const auto result = ::GetProcAddress(alias ? UnwrapHackAliasHandle(module) : module, lookup);
    if (!result) {
        const DWORD error = ::GetLastError();
        // Report the caller's original request, including unshifted MMHack
        // ordinals. Diagnostics may themselves perform module lookups.
        static thread_local bool reporting = false;
        if (legacyExportFailureObserver && !reporting) {
            reporting = true;
            legacyExportFailureObserver(_ReturnAddress(), module, procName, error);
            reporting = false;
        }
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
    for (const auto* library : legacyLoaderLibraries) {
        BindLegacyLookup(module, library, "GetModuleHandleW", reinterpret_cast<void*>(&LegacyGetModuleHandleW), routes);
        BindLegacyLookup(module, library, "GetModuleHandleA", reinterpret_cast<void*>(&LegacyGetModuleHandleA), routes);
    }
}

template<class Rewrite>
inline void BindLegacyModuleLookups(HMODULE module, bool bindHandles,
                                    std::vector<std::unique_ptr<Rewrite>>& routes) {
    if (!module) return;
    if (bindHandles) BindLegacyModuleHandles(module, routes);
    const auto add = [&](const char* library, const char* name, auto address) {
        BindLegacyLookup(module, library, name, reinterpret_cast<void*>(address), routes);
    };
    for (const auto* library : legacyLoaderLibraries) {
        add(library, "GetModuleHandleExW", &LegacyGetModuleHandleExW);
        add(library, "GetModuleHandleExA", &LegacyGetModuleHandleExA);
        add(library, "LoadLibraryW", &LegacyLoadLibraryW<Rewrite>);
        add(library, "LoadLibraryA", &LegacyLoadLibraryA<Rewrite>);
        add(library, "LoadLibraryExW", &LegacyLoadLibraryExW<Rewrite>);
        add(library, "LoadLibraryExA", &LegacyLoadLibraryExA<Rewrite>);
        add(library, "GetProcAddress", &LegacyGetProcAddress);
        add(library, "FreeLibrary", &LegacyFreeLibrary<Rewrite>);
    }
}
}  // namespace mikumikustudio::plugins
