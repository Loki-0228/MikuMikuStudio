#include MMS_MMD_REFERENCE_HEADER
#include "legacy_main_data_binding.hpp"
#include "legacy_import_rewrite.hpp"
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace mikumikustudio::plugins;
using Function = HMODULE(WINAPI*)(LPCWSTR);
using Hook = mmp::WinAPIHooker<Function>;
namespace {
unsigned checks = 0, requests = 0;
bool enabled = false;
std::vector<std::unique_ptr<LegacyImportRewrite>> batches;
std::unique_ptr<Hook> first, second;
std::atomic<unsigned> firstCalls{0}, secondCalls{0};
HMODULE overrideModule = nullptr;
bool throwInHook = false;
DWORD hookError = 0;
LegacyMainDataBinding* retireInHook = nullptr;
bool retiredDuringHook = false;
Function rawOriginal = nullptr;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) throw std::runtime_error(message);
}
HMODULE WINAPI First(LPCWSTR name) {
    ++firstCalls;
    if (throwInHook) throw 42;
    if (!name && overrideModule) return overrideModule;
    const auto result = (*first)(name);
    if (hookError) SetLastError(hookError);
    return result;
}
HMODULE WINAPI Second(LPCWSTR name) { ++secondCalls; return (*second)(name); }
HMODULE WINAPI Retiring(LPCWSTR name) {
    retiredDuringHook = !retireInHook->Unbind();
    return rawOriginal(name);
}
HMODULE WINAPI Forward(LPCWSTR name) { return rawOriginal(name); }
struct Fixture {
    HMODULE module;
    void* (*root)();
    HMODULE (*host)();
    HMODULE (*named)();
    UINT_PTR (*offset)();
    Function (*query)();
    explicit Fixture(const wchar_t* path) : module(LoadLibraryW(path)) {
        Check(module != nullptr, "fixture load");
        root = reinterpret_cast<decltype(root)>(GetProcAddress(module, "ReferenceRoot"));
        host = reinterpret_cast<decltype(host)>(GetProcAddress(module, "RealHostModule"));
        named = reinterpret_cast<decltype(named)>(GetProcAddress(module, "NamedModule"));
        offset = reinterpret_cast<decltype(offset)>(GetProcAddress(module, "UnrelatedOffset"));
        query = reinterpret_cast<decltype(query)>(GetProcAddress(module, "CachedModuleQuery"));
        Check(root && host && named && offset && query, "fixture exports");
    }
    ~Fixture() { FreeLibrary(module); }
};
void Drain() {
    second.reset(); first.reset();
    for (auto it = batches.rbegin(); it != batches.rend(); ++it) Check((*it)->Restore(), "restore routed batch");
    batches.clear();
}
void ReferenceHooks(Fixture& a, Fixture& b, bool lowerFirst) {
    int rootA = 1, rootB = 2;
    const auto real = GetModuleHandleW(nullptr), kernel = GetModuleHandleW(L"kernel32.dll");
    LegacyMainDataBinding bindA(a.module), bindB(b.module);
    bindA.Publish(&rootA); bindB.Publish(&rootB);
    first = std::make_unique<Hook>();
    Check(first->hook("kernel32.dll", "GetModuleHandleW", First), "reference first hook");
    const auto calls = firstCalls.load();
    Check(a.root() == &rootA && b.root() == &rootB && firstCalls == calls + 2, "both getters must reach hook and retain distinct roots");
    Check(a.host() == real && a.named() == kernel && a.offset() == reinterpret_cast<UINT_PTR>(real) + 0x123456,
        "ordinary queries must preserve native semantics");
    Check((*first)(nullptr) == real, "reference original must be native, not the getter adapter");
    const auto cached = a.query();
    const auto cachedBefore = firstCalls.load();
    Check(cached(nullptr) == real && firstCalls == cachedBefore + 1, "cached import must retain its forwarding context");
    hookError = 0x1234abcd;
    const auto ordinaryResult = a.host(); const auto ordinaryError = GetLastError();
    const auto getterResult = a.root(); const auto getterError = GetLastError();
    Check(ordinaryResult == real && getterResult == &rootA && ordinaryError == hookError && getterError == hookError,
        "adapter cleanup changed the hook's Win32 last error");
    hookError = 0;
    bool worker = false;
    std::thread thread([&] { worker = a.root() == nullptr && b.root() == nullptr && a.host() == real; });
    thread.join();
    Check(worker, "hook bypassed getter thread confinement");
    unsigned acquisitions = 0;
    auto lazy = std::make_shared<int>(3);
    bindA.SetResolver([&]() -> std::shared_ptr<void> {
        ++acquisitions;
        Check(a.root() == nullptr, "recursive resolver root");
        Check(b.root() == &rootB, "peer getter inside hooked resolver");
        return lazy;
    });
    Check(a.root() == lazy.get() && acquisitions == 1, "hooked lazy acquisition");
    bindA.Publish(&rootA);
    // A plugin is allowed to supply an alternate module/anchor. Do not replace
    // its result merely because this caller uses the SDK getter pattern.
    auto* custom = VirtualAlloc(nullptr, 0x145000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Check(custom != nullptr, "custom anchor allocation");
    *reinterpret_cast<void**>(static_cast<unsigned char*>(custom) + 0x1445f8) = &rootB;
    overrideModule = static_cast<HMODULE>(custom);
    Check(a.root() == &rootB && a.host() == overrideModule && a.named() == kernel, "custom hook result was overwritten");
    overrideModule = nullptr;
    Check(VirtualFree(custom, 0, MEM_RELEASE) != FALSE, "custom anchor release");
    throwInHook = true;
    bool caught = false;
    try { (void)a.root(); } catch (int value) { caught = value == 42; }
    throwInHook = false;
    Check(caught && a.root() == &rootA, "forwarding exception corrupted binding state");
    second = std::make_unique<Hook>();
    Check(second->hook("kernel32.dll", "GetModuleHandleW", Second), "reference upper hook");
    const auto firstBefore = firstCalls.load(), secondBefore = secondCalls.load();
    Check(a.root() == &rootA && firstCalls == firstBefore + 1 && secondCalls == secondBefore + 1,
        "two-layer getter forwarding");
    if (lowerFirst) {
        first->reset();
        const auto before = secondCalls.load();
        Check(a.root() == &rootA && secondCalls == before, "lower-first reset must match reference native restoration");
        second->reset();
    } else {
        second->reset();
        const auto before = firstCalls.load();
        Check(a.root() == &rootA && firstCalls == before + 1, "upper-first reset lost lower hook");
        first->reset();
    }
    Drain();
    Check(a.root() == &rootA && b.root() == &rootB, "getter after all rewrites restore");
    Check(bindA.Unbind() && bindB.Unbind(), "binding teardown after hook exception and chain");
}
void Retirement(Fixture& fixture) {
    int root = 4;
    {
        LegacyMainDataBinding binding(fixture.module);
        binding.Publish(&root);
        LegacyImportRewrite rewrite({fixture.module}, "kernel32.dll", "GetModuleHandleW", reinterpret_cast<void*>(Retiring));
        rawOriginal = reinterpret_cast<Function>(rewrite.Original());
        retireInHook = &binding; retiredDuringHook = false;
        Check(rewrite.Install(), "retiring hook install");
        Check(fixture.root() == nullptr && retiredDuringHook, "in-flight retirement must defer adapter removal and close root");
        Check(!binding.Unbind(), "active forwarding hook must retain adapter");
        Check(rewrite.Restore() && binding.Unbind(), "retirement retry after hook drains");
        retireInHook = nullptr;
    }
    {
        LegacyMainDataBinding binding(fixture.module);
        binding.Publish(&root);
        LegacyImportRewrite stale({fixture.module}, "kernel32.dll", "GetModuleHandleW", reinterpret_cast<void*>(Forward));
        rawOriginal = reinterpret_cast<Function>(stale.Original());
        const auto cached = fixture.query();
        Check(binding.Unbind(), "unbind before a prepared plan publishes");
        Check(cached(nullptr) == GetModuleHandleW(nullptr), "retained adapter context after binding expiry");
        LegacyMainDataBinding replacement(fixture.module);
        replacement.Publish(&root);
        Check(!stale.Install() && fixture.root() == &root, "stale route must not attach to a later binding");
        Check(replacement.Unbind(), "replacement binding cleanup");
    }
}
}
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRewriteFunction(
        const char* module, const char* function, void* replacement, int ordinal) {
    if (!enabled) return nullptr;
    ++requests;
    auto batch = LegacyImportRewrite::PrepareProcess(module, function, replacement, ordinal);
    const auto original = batch->Original();
    batches.push_back(std::move(batch));
    Check(batches.back()->Install(), "conformance host process rewrite");
    return original;
}
int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 3, "optimized and unoptimized fixtures required");
        Fixture optimized(argv[1]), unoptimized(argv[2]);
        enabled = true;
        ReferenceHooks(optimized, unoptimized, false);
        ReferenceHooks(unoptimized, optimized, true);
        Retirement(optimized); Retirement(unoptimized);
        enabled = false;
        std::cout << "PASS " << checks << " getter/hook composition checks; " << requests << " reference provider requests\n";
        return 0;
    } catch (const std::exception& error) {
        enabled = false;
        std::cerr << "FAIL " << error.what() << '\n';
        // Fatal conformance failures terminate this isolated process; do not
        // run static Hook destructors after the fixture stack has unwound.
        ExitProcess(1);
    }
}
