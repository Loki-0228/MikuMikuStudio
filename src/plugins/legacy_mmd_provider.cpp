#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <map>
#include <memory>
#include <mutex>
#include <intrin.h>

namespace {
struct HostBridge;
const HostBridge& Bridge();
struct HostBridge {
    using Find = void*(__cdecl*)(const char*);
    using Rewrite = void*(__cdecl*)(const char*, const char*, void*, int);
    using RewriteRequest = void*(__cdecl*)(const void*, const char*, const char*, void*, int);
    using GetWindow = HWND(__cdecl*)();
    using Request = int(__cdecl*)(const void*, int, int, int);
    using Allocate = int(__cdecl*)();
    using Reserve = bool(__cdecl*)(int, int);
    Find find = nullptr;
    Rewrite rewrite = nullptr;
    RewriteRequest rewriteRequest = nullptr;
    GetWindow getWindow = nullptr;
    Request request = nullptr;
    Allocate allocate = nullptr;
    Reserve reserve = nullptr;
    HMODULE provider = nullptr;
    HostBridge() noexcept {
        const auto error = GetLastError();
        const auto executable = GetModuleHandleW(nullptr);
        find = reinterpret_cast<Find>(GetProcAddress(executable, "MMSLegacyMmdFindPlugin"));
        rewrite = reinterpret_cast<Rewrite>(GetProcAddress(executable, "MMSLegacyMmdRewriteFunction"));
        rewriteRequest = reinterpret_cast<RewriteRequest>(GetProcAddress(executable, "MMSLegacyMmdRequestRewriteFunction"));
        getWindow = reinterpret_cast<GetWindow>(GetProcAddress(executable, "MMSLegacyMmdGetWindow"));
        request = reinterpret_cast<Request>(GetProcAddress(executable, "MMSLegacyMmdRequestMessageIds"));
        allocate = reinterpret_cast<Allocate>(GetProcAddress(executable, "MMSLegacyMmdAllocateMenuId"));
        reserve = reinterpret_cast<Reserve>(GetProcAddress(executable, "MMSLegacyMmdReserveMessageIds"));
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&Bridge), &provider);
        SetLastError(error);
    }
};
const HostBridge& Bridge() {
    // Resolve every entry before the first RewriteFunction can publish hooks.
    // EXE exports live for the process lifetime. Cache addresses, never HWNDs
    // or plugin objects; those values still come from the live host on each call.
    // This provider's own handle is borrowed and must not prevent DLL unload.
    static const HostBridge bridge;
    return bridge;
}
}

// Public binder ABI from oigami's MMDPlugin header. Weak bookkeeping is cleared
// before unloading a plugin, while its control-block destructors are mapped.
namespace mmp::detail {
struct IFuncBinderImpl {
    __declspec(dllexport) static void addPrev(std::shared_ptr<IFuncBinderImpl>, void*, void*);
    __declspec(dllexport) static void deleteFunc(void*);
protected:
    IFuncBinderImpl() = default;
    virtual ~IFuncBinderImpl() = default;
    virtual void add_prev(std::shared_ptr<IFuncBinderImpl>) = 0;
};
namespace {
std::mutex binderMutex;
struct BinderRecord {
    std::weak_ptr<IFuncBinderImpl> value;
    explicit BinderRecord(const std::shared_ptr<IFuncBinderImpl>& binder) : value(binder) {}
};
std::map<void*, std::shared_ptr<BinderRecord>> binders;
}
void IFuncBinderImpl::addPrev(std::shared_ptr<IFuncBinderImpl> next, void* previous, void* replacement) {
    auto published = std::make_shared<BinderRecord>(next);
    std::shared_ptr<BinderRecord> displaced;
    std::shared_ptr<IFuncBinderImpl> old;
    {
        std::lock_guard<std::mutex> lock(binderMutex);
        if (auto it = binders.find(previous); it != binders.end()) old = it->second->value.lock();
        auto& slot = binders[replacement];
        displaced = std::move(slot);
        slot = published;
    }
    // Both the virtual call and the last strong/weak releases can enter plugin
    // code. Never perform them under the registry mutex. Publishing first lets
    // reentrant deletion/replacement take precedence over this operation.
    try { if (old) old->add_prev(next); }
    catch (...) {
        std::shared_ptr<BinderRecord> discarded;
        {
            std::lock_guard<std::mutex> lock(binderMutex);
            auto it = binders.find(replacement);
            // A nested operation may have installed a newer registration.
            // Record identity avoids undoing it, even for the same binder.
            if (it != binders.end() && it->second == published) {
                if (displaced) it->second.swap(displaced);
                else { discarded = std::move(it->second); binders.erase(it); }
            }
        }
        throw;
    }
}
void IFuncBinderImpl::deleteFunc(void* replacement) {
    std::shared_ptr<BinderRecord> removed;
    {
        std::lock_guard<std::mutex> lock(binderMutex);
        auto it = binders.find(replacement);
        if (it != binders.end()) { removed = std::move(it->second); binders.erase(it); }
    }
}
void ClearBinders() {
    decltype(binders) removed;
    {
        std::lock_guard<std::mutex> lock(binderMutex);
        removed.swap(binders);
    }
}
}

extern "C" __declspec(dllexport) void __cdecl MMSClearLegacyHookBinders() { mmp::detail::ClearBinders(); }

extern "C" __declspec(dllexport) int __cdecl getMMDPluginVersion() {
    // The upstream 0.41 x64 distribution returns 40 from this export.
    // This is the provider API version, independent of plugin factory ABI 1..4.
    return 40;
}

struct MMDPluginDLL3;
namespace mmp {
__declspec(dllexport) MMDPluginDLL3* getDLL3Object(const char* title) {
    const auto find = Bridge().find;
    return find ? static_cast<MMDPluginDLL3*>(find(title)) : nullptr;
}
}

extern "C" __declspec(dllexport) HMODULE __cdecl getMMDPluginModule() {
    return Bridge().provider;
}

__declspec(dllexport) void* __cdecl RewriteFunction(const char* module, const char* function, void* replacement, int ordinal) {
    if (const auto request = Bridge().rewriteRequest)
        return request(_ReturnAddress(), module, function, replacement, ordinal);
    const auto rewrite = Bridge().rewrite;
    return rewrite ? rewrite(module, function, replacement, ordinal) : nullptr;
}

extern "C" __declspec(dllexport) HWND __cdecl getHWND() {
    const auto getWindow = Bridge().getWindow;
    return getWindow ? getWindow() : nullptr;
}

extern "C" __declspec(dllexport) int __cdecl createWM_APP_ID() {
    if (const auto request = Bridge().request)
        return request(_ReturnAddress(), 0, 0, 0);
    const auto allocate = Bridge().allocate;
    return allocate ? allocate() : -1;
}

extern "C" __declspec(dllexport) bool __cdecl reserveWM_APP_ID(int first, int last) {
    if (const auto request = Bridge().request)
        return request(_ReturnAddress(), 1, first, last) == 1;
    const auto reserve = Bridge().reserve;
    return reserve && reserve(first, last);
}
