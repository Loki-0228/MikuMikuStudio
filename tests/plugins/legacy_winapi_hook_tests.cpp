#include MMS_MMD_REFERENCE_HEADER
#include "legacy_import_rewrite.hpp"
#include <Psapi.h>
#include <TlHelp32.h>
#include <iostream>
#include <atomic>
#include <stdexcept>
#include <thread>
#include <vector>
#include <cstring>
#include <type_traits>

extern "C" __declspec(dllimport) void __cdecl MMSClearLegacyHookBinders();
using mikumikustudio::plugins::LegacyImportRewrite;
namespace {
using Function = int(__cdecl*)(int);
using Hook = mmp::WinAPIHooker<Function>;
using StdcallFn = int(__stdcall*)(int, double);
using ThiscallFn = int(__thiscall*)(void*, int);
using VectorcallFn = float(__vectorcall*)(float, float);

static_assert(std::is_same_v<mmp::detail::get_call_type::getArgTypeList<Function>, void(*)(int)>,
              "get_call_type __cdecl");
static_assert(std::is_same_v<mmp::detail::get_call_type::getArgTypeList<StdcallFn>, void(*)(int, double)>,
              "get_call_type __stdcall");
static_assert(std::is_same_v<mmp::detail::get_call_type::getArgTypeList<ThiscallFn>, void(*)(void*, int)>,
              "get_call_type __thiscall");
static_assert(std::is_same_v<mmp::detail::get_call_type::getArgTypeList<VectorcallFn>, void(*)(float, float)>,
              "get_call_type __vectorcall");
static_assert(std::is_same_v<Hook, mmp::detail::WinAPIHookerImpl<Function, void(*)(int)>>,
              "WinAPIHooker alias");
static_assert(std::is_same_v<Hook::Result, int>, "WinAPIHookerImpl::Result");
static_assert(std::is_same_v<mmp::WinAPIHooker<VectorcallFn>::Result, float>,
              "WinAPIHooker __vectorcall Result");
static_assert(std::is_default_constructible_v<Hook>, "WinAPIHooker default constructible");
static_assert(!std::is_copy_constructible_v<Hook>, "WinAPIHooker copy ctor deleted");
static_assert(std::is_abstract_v<mmp::detail::IFuncBinderImpl>, "IFuncBinderImpl abstract");
static_assert(std::has_virtual_destructor_v<mmp::detail::IFuncBinderImpl>, "IFuncBinderImpl virtual dtor");
using TestFuncBinder = mmp::detail::FuncBinderImpl<int, Function, int>;
static_assert(std::is_base_of_v<mmp::detail::IFuncBinderImpl, TestFuncBinder>,
              "FuncBinderImpl inherits IFuncBinderImpl");
static_assert(std::is_base_of_v<std::enable_shared_from_this<TestFuncBinder>, TestFuncBinder>,
              "FuncBinderImpl inherits enable_shared_from_this");
constexpr char dependency[] = "legacy_import_rewrite_dependency.dll";
std::vector<std::unique_ptr<LegacyImportRewrite>> rewrites;
std::unique_ptr<Hook> firstHook, secondHook;
bool enabled = false;
unsigned requests = 0, failures = 0, checks = 0;
size_t lastSlots = 0;
HWND bridgeWindow = reinterpret_cast<HWND>(UINT_PTR(0x100));
HMODULE expectedProvider = nullptr;
const void* bridgeCaller = nullptr;
using FindPlugin = void*(__cdecl*)(const char*);
FindPlugin findPlugin = nullptr;
bool QueryProviderBridge() {
    return getHWND() == bridgeWindow && getMMDPluginModule() == expectedProvider &&
        findPlugin("bridge-fixture") == reinterpret_cast<void*>(UINT_PTR(0x4567)) &&
        createWM_APP_ID() == 0x9234 && reserveWM_APP_ID(0x9100, 0x91ff);
}
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
int __cdecl First(int value) { return 100 + (*firstHook)(value); }
int __cdecl Second(int value) { return 200 + (*secondHook)(value); }
int __cdecl Pulse(int value) { return value + 700; }
struct Module {
    HMODULE handle = nullptr;
    explicit Module(const wchar_t* path) {
        auto file = std::filesystem::path(path).make_preferred();
        handle = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        Check(handle != nullptr, "load fixture");
    }
    Function Named() const { return reinterpret_cast<Function>(GetProcAddress(handle, "InvokeNamed")); }
    ~Module() { if (handle) FreeLibrary(handle); }
};
bool Loaded(const void* address) {
    HMODULE module = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(address), &module) != 0;
}
void Drain() {
    firstHook.reset(); secondHook.reset();
    for (auto it = rewrites.rbegin(); it != rewrites.rend(); ++it) Check((*it)->Restore(), "withdraw test-host rewrite");
    rewrites.clear();
    MMSClearLegacyHookBinders();
    Check(failures == 0, "test-host rewrite failed");
}
void Single(Module& first, Module& second) {
    firstHook = std::make_unique<Hook>();
    Check(firstHook->hook(dependency, "NamedValue", First), "reference hook rejected");
    Check(lastSlots == 2 && first.Named()(1) == 111 && second.Named()(1) == 111, "process-wide reference hook calls");
    Check((*firstHook)(1) == 11, "reference original function forwarding");
    firstHook->reset();
    Check(first.Named()(1) == 11 && second.Named()(1) == 11, "reference reset");
    const auto afterReset = requests;
    firstHook->reset();
    Check(requests == afterReset, "hook wrapper repeated reset should be inert");
    firstHook.reset();
    Check(requests == afterReset + 1 && failures == 0, "binder destructor repeats original rewrite");
    Drain();
    Check(first.Named()(1) == 11 && second.Named()(1) == 11, "single-hook test teardown");
    // Unhooked default-constructed wrappers (including __vectorcall) must reset/destroy cleanly.
    Hook idleHook;
    idleHook.reset();
    mmp::WinAPIHooker<VectorcallFn> idleVectorHook;
    idleVectorHook.reset();
    Check(requests == afterReset + 1, "unhooked wrapper reset/destroy must not issue rewrites");
}
void Rebind(Module& first, Module& second) {
    firstHook = std::make_unique<Hook>();
    firstHook->hook(dependency, "NamedValue", First);
    Check(first.Named()(1) == 111 && second.Named()(1) == 111, "initial binding before reuse");
    firstHook->reset();
    const auto before = requests;
    firstHook->hook(dependency, "NamedValue", First);
    // The SDK assigns the new shared_ptr before destroying the previous
    // binder. That destructor requests a second restore after registration.
    Check(requests == before + 2 && first.Named()(1) == 11 && second.Named()(1) == 11,
          "same wrapper rebind followed by old binder restore");
    firstHook.reset();
    firstHook = std::make_unique<Hook>();
    firstHook->hook(dependency, "NamedValue", First);
    Check(first.Named()(1) == 111 && second.Named()(1) == 111, "fresh wrapper installs after old binder destruction");
    Drain();
    std::cout << "PASS reference reset, same wrapper rebind, fresh binding\n";
}
void Chain(Module& first, Module& second, bool lowerFirst) {
    firstHook = std::make_unique<Hook>(); secondHook = std::make_unique<Hook>();
    firstHook->hook(dependency, "NamedValue", First);
    secondHook->hook(dependency, "NamedValue", Second);
    Check(first.Named()(1) == 311 && second.Named()(1) == 311, "two reference hooks failed to call predecessors");
    Check((*secondHook)(1) == 111, "upper binder original is lower replacement");
    if (lowerFirst) {
        firstHook->reset();
        // The unmodified reference reset writes the native address to the IAT
        // and updates its successor's original. It does not keep the upper
        // replacement installed. Record this behavior rather than inventing it.
        Check(first.Named()(1) == 11 && (*secondHook)(1) == 11, "reference lower-first reset semantics");
        secondHook->reset();
    } else {
        secondHook->reset();
        Check(first.Named()(1) == 111 && second.Named()(1) == 111, "upper-first reset lost lower hook");
        firstHook->reset();
    }
    Check(first.Named()(1) == 11 && second.Named()(1) == 11, "final reference chain reset");
    Drain();
    Check(first.Named()(1) == 11, "chain test teardown");
}
void SnapshotLifetime(Module& first, const wchar_t* secondPath, const wchar_t* unrelatedPath) {
    auto unrelated = std::make_unique<Module>(unrelatedPath);
    auto* unrelatedAddress = reinterpret_cast<void*>(GetProcAddress(unrelated->handle, "UnrelatedValue"));
    Check(unrelatedAddress && Loaded(unrelatedAddress), "unrelated module address");
    firstHook = std::make_unique<Hook>();
    firstHook->hook(dependency, "NamedValue", First);
    Check(lastSlots == 1 && first.Named()(1) == 111, "initial process snapshot");
    unrelated.reset();
    Check(!Loaded(unrelatedAddress), "process rewrite retained unrelated module");
    {
        Module later(secondPath);
        Check(later.Named()(1) == 11, "snapshot unexpectedly hooks a later-loaded image");
        firstHook->reset();
        Check(lastSlots == 2 && first.Named()(1) == 11 && later.Named()(1) == 11,
            "reset request did not take a fresh snapshot with mixed original/replacement slots");
        Drain();
    }
}
void ModuleChurn(Module& first, const wchar_t* unrelatedPath) {
    const auto file = std::filesystem::path(unrelatedPath).make_preferred();
    std::atomic<bool> stop{false}, loadFailed{false};
    std::atomic<unsigned> loads{0};
    std::thread worker([&] {
        while (!stop) {
            const auto module = LoadLibraryExW(file.c_str(), nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!module) { loadFailed = true; break; }
            ++loads;
            if (!FreeLibrary(module)) { loadFailed = true; break; }
            std::this_thread::yield();
        }
    });
    std::exception_ptr failure;
    try {
        while (!loads && !loadFailed) std::this_thread::yield();
        for (unsigned i = 0; i < 100; ++i) {
            auto batch = LegacyImportRewrite::PrepareProcess(dependency, "NamedValue", reinterpret_cast<void*>(Pulse));
            Check(batch->SlotCount() == 1 && batch->Install() && first.Named()(1) == 701,
                "snapshot while unrelated module loads/unloads");
            Check(batch->Restore() && first.Named()(1) == 11, "restore during module churn");
        }
    } catch (...) { failure = std::current_exception(); }
    stop = true; worker.join();
    if (failure) std::rethrow_exception(failure);
    Check(!loadFailed && loads > 0, "module churn worker failed");
    std::cout << "module churn acquisitions: " << loads << '\n';
}
template<class F> struct SystemHookProbe;
template<class R, class... Args> struct SystemHookProbe<R(WINAPI*)(Args...)> {
    using Function = R(WINAPI*)(Args...);
    using Wrapper = mmp::WinAPIHooker<Function>;
    inline static SystemHookProbe* active = nullptr;
    Function fallback = nullptr;
    std::unique_ptr<Wrapper> wrapper;
    unsigned calls = 0, premature = 0, recursive = 0;
    bool ready = false;
    bool queryBridge = false, bridgeValid = true;
    inline static thread_local bool inCallback = false;
    static R WINAPI Replacement(Args... args) {
        auto& probe = *active;
        ++probe.calls;
        if (!probe.ready) { ++probe.premature; return probe.fallback(args...); }
        if (probe.queryBridge) {
            if (inCallback) ++probe.recursive;
            else {
                inCallback = true;
                probe.bridgeValid = QueryProviderBridge() && probe.bridgeValid;
                inCallback = false;
            }
        }
        return (*probe.wrapper)(args...);
    }
};
template<class F, class Action> void SystemHook(const char* name, F, Action action, bool queryBridge = false) {
    using Probe = SystemHookProbe<F>;
    Probe probe;
    probe.queryBridge = queryBridge;
    bridgeWindow = reinterpret_cast<HWND>(reinterpret_cast<UINT_PTR>(bridgeWindow) + 1);
    probe.fallback = reinterpret_cast<F>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), name));
    Check(probe.fallback != nullptr, "system fixture export missing");
    Probe::active = &probe;
    probe.wrapper = std::make_unique<typename Probe::Wrapper>();
    const auto earlierFailures = failures;
    probe.wrapper->hook("kernel32.dll", name, &Probe::Replacement);
    const bool installed = failures == earlierFailures && lastSlots > 0;
    probe.ready = installed;
    const bool actionPassed = installed && action();
    probe.ready = false;
    probe.wrapper.reset();
    Drain();
    Probe::active = nullptr;
    std::cout << "system hook " << name << ": callbacks=" << probe.calls << ", internal=" << probe.premature
              << ", recursive=" << probe.recursive << '\n';
    Check(installed && actionPassed && probe.calls > 0, "system hook did not intercept ordinary caller");
    Check(probe.premature == 0, "system replacement entered during installation or withdrawal");
    if (queryBridge) {
        Check(probe.bridgeValid && probe.recursive == 0, "provider SDK query recursively entered a system hook");
        HMODULE callerModule = nullptr;
        Check(bridgeCaller && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(bridgeCaller), &callerModule) && callerModule == GetModuleHandleW(nullptr),
            "provider bridge lost message caller identity");
    }
}
void SystemHooks() {
    auto* page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Check(page != nullptr, "system hook fixture page");
    try {
        SystemHook("VirtualProtect", &VirtualProtect, [&] {
            DWORD previous = 0, ignored = 0;
            return VirtualProtect(page, 4096, PAGE_READONLY, &previous) &&
                VirtualProtect(page, 4096, previous, &ignored);
        });
        SystemHook("VirtualQuery", &VirtualQuery, [&] {
            MEMORY_BASIC_INFORMATION info{};
            return VirtualQuery(page, &info, sizeof(info)) && info.State == MEM_COMMIT;
        });
    } catch (...) { VirtualFree(page, 0, MEM_RELEASE); throw; }
    VirtualFree(page, 0, MEM_RELEASE);
    SystemHook("GetModuleHandleExW", &GetModuleHandleExW, [] {
        HMODULE module = nullptr;
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(First), &module) && module == GetModuleHandleW(nullptr);
    });
    SystemHook("FreeLibrary", &FreeLibrary, [] {
        HMODULE module = nullptr;
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(First), &module) && FreeLibrary(module);
    });
    SystemHook("K32GetModuleInformation", &GetModuleInformation, [] {
        MODULEINFO info{};
        return GetModuleInformation(GetCurrentProcess(), GetModuleHandleW(nullptr), &info, sizeof(info)) &&
            info.lpBaseOfDll == GetModuleHandleW(nullptr) && info.SizeOfImage > 0;
    });
    SystemHook("GetCurrentProcess", &GetCurrentProcess, [] { return GetCurrentProcess() == HANDLE(INT_PTR(-1)); });
    const auto actualPid = GetCurrentProcessId();
    SystemHook("GetCurrentProcessId", &GetCurrentProcessId, [&] { return GetCurrentProcessId() == actualPid; });
    SystemHook("CreateToolhelp32Snapshot", &CreateToolhelp32Snapshot, [&] {
        const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, actualPid);
        return snapshot != INVALID_HANDLE_VALUE && CloseHandle(snapshot);
    });
    SystemHook("Module32FirstW", &Module32FirstW, [&] {
        const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, actualPid);
        if (snapshot == INVALID_HANDLE_VALUE) return false;
        MODULEENTRY32W entry{}; entry.dwSize = sizeof(entry);
        const bool first = Module32FirstW(snapshot, &entry) != FALSE;
        return CloseHandle(snapshot) && first;
    });
    SystemHook("Module32NextW", &Module32NextW, [&] {
        const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, actualPid);
        if (snapshot == INVALID_HANDLE_VALUE) return false;
        MODULEENTRY32W entry{}; entry.dwSize = sizeof(entry);
        const bool next = Module32FirstW(snapshot, &entry) && Module32NextW(snapshot, &entry);
        return CloseHandle(snapshot) && next;
    });
    SystemHook("CloseHandle", &CloseHandle, [] {
        const auto event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return event && CloseHandle(event);
    });
    SystemHook("GetLastError", &GetLastError, [] {
        SetLastError(0x12345678); return GetLastError() == 0x12345678;
    });
    SystemHook("lstrcmpiA", &lstrcmpiA, [] { return lstrcmpiA("module", "MODULE") == 0; });
}
void ProviderHooks() {
    SystemHook("GetProcAddress", &GetProcAddress, [] {
        return GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentProcessId") != nullptr;
    }, true);
    const auto executable = GetModuleHandleW(nullptr);
    SystemHook("GetModuleHandleW", &GetModuleHandleW, [&] { return GetModuleHandleW(nullptr) == executable; }, true);
    SystemHook("GetModuleHandleExW", &GetModuleHandleExW, [&] {
        HMODULE found = nullptr;
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(First), &found) && found == executable;
    }, true);
}
}

extern "C" __declspec(dllexport) HWND __cdecl MMSLegacyMmdGetWindow() { return bridgeWindow; }
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdFindPlugin(const char* title) {
    return title && !std::strcmp(title, "bridge-fixture") ? reinterpret_cast<void*>(UINT_PTR(0x4567)) : nullptr;
}
extern "C" __declspec(dllexport) int __cdecl MMSLegacyMmdRequestMessageIds(const void* caller, int operation, int first, int last) {
    bridgeCaller = caller;
    if (!caller) return -1;
    return operation == 0 ? 0x9234 : int(operation == 1 && first == 0x9100 && last == 0x91ff);
}

// Isolated conformance host only. Production must add session ownership and
// arbitrary-signature in-flight accounting before exposing the same operation.
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRewriteFunction(
        const char* module, const char* function, void* replacement, int ordinal) {
    if (!enabled) return nullptr;
    ++requests;
    try {
        auto batch = LegacyImportRewrite::PrepareProcess(module, function, replacement, ordinal);
        lastSlots = batch->SlotCount();
        if (!lastSlots) return nullptr;
        const auto original = batch->Original();
        rewrites.push_back(std::move(batch)); // Retain before publishing callbacks.
        if (!rewrites.back()->Install()) { ++failures; rewrites.pop_back(); return nullptr; }
        return original;
    } catch (const std::exception& error) {
        ++failures; std::cerr << "rewrite failed: " << error.what() << '\n'; return nullptr;
    }
}
int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 4 || argc == 5, "two importer paths and unrelated module required");
        expectedProvider = GetModuleHandleW(L"MMDPlugin.dll");
        findPlugin = reinterpret_cast<FindPlugin>(GetProcAddress(expectedProvider, "?getDLL3Object@mmp@@YAPEAUMMDPluginDLL3@@PEBD@Z"));
        Check(expectedProvider && findPlugin, "provider query fixture exports missing");
        enabled = true;
        if (argc == 4) {
            Module first(argv[1]);
            {
                Module second(argv[2]);
                Single(first, second); Rebind(first, second);
                Chain(first, second, false); Chain(first, second, true);
            }
            SnapshotLifetime(first, argv[2], argv[3]);
            ModuleChurn(first, argv[3]);
        }
        if (argc == 4 || std::wstring(argv[4]) != L"provider-only") SystemHooks();
        ProviderHooks();
        enabled = false;
        std::cout << "PASS " << checks << " process snapshot / reference WinAPIHooker checks; " << requests << " public provider rewrites\n";
        return 0;
    } catch (const std::exception& error) {
        enabled = false;
        std::cerr << "FAIL " << error.what() << '\n'; return 1;
    }
}
