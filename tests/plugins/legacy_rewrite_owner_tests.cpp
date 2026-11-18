#include "legacy_rewrite_owner.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

using mikumikustudio::plugins::LegacyRewriteOwner;
namespace {
constexpr DWORD marker = 0x87654321;
constexpr UINT wake = WM_APP + 0x501;
unsigned checks = 0;
std::atomic<unsigned> accepted{0}, rejected{0}, oldCalls{0}, badArguments{0};
thread_local const void* activeContext = nullptr;
struct Identity { std::atomic<unsigned> requests{0}; };
std::mutex blockMutex;
std::condition_variable blockCondition;
bool blockNext = false, entered = false, released = false;
void Check(bool condition, const char* text) {
    ++checks;
    if (!condition) throw std::runtime_error(text);
}
DWORD WINAPI Original() { return marker; }
struct Fixture {
    HMODULE module;
    DWORD(__cdecl* probe)(bool, bool);
    explicit Fixture(const wchar_t* path) : module(LoadLibraryW(path)) {
        Check(module != nullptr, "caller fixture load");
        probe = reinterpret_cast<decltype(probe)>(GetProcAddress(module, "CallerProbe"));
        Check(probe != nullptr, "caller fixture export");
    }
    ~Fixture() { FreeLibrary(module); }
};
void Basic(Fixture& a, Fixture& b, HWND window) {
    Identity one, two;
    LegacyRewriteOwner ownerA, ownerB;
    ownerA.Bind(&one, {a.module, a.module}, window, wake);
    ownerB.Bind(&two, {b.module}, window, wake);
    Check(a.probe(true, false) == marker && one.requests == 3 && two.requests == 0,
        "reference ctor/reset/dtor must retain the DLL caller, not provider or replacement module");
    Check(b.probe(true, true) == marker && two.requests == 3, "worker request lost its private-module identity");
    activeContext = &two;
    Check(a.probe(true, false) == marker && one.requests == 6, "unrelated active callback stole a unique caller's ownership");
    activeContext = nullptr;
    auto lease = LegacyRewriteOwner::Acquire(reinterpret_cast<void*>(a.probe));
    Check(lease && lease.Context() == &one, "explicit lease acquisition");
    auto moved = std::move(lease);
    Check(!lease && moved && !ownerA.Retire(), "move must retain exactly one in-flight request");
    moved = {};
    Check(ownerA.Retire(), "move release did not drain request");
    const auto before = rejected.load();
    a.probe(false, true);
    Check(rejected == before + 3 && oldCalls == 0, "rejected new bridge must not fall back to unowned legacy callback");
    Check(!LegacyRewriteOwner::Acquire(reinterpret_cast<void*>(&Original), &one), "active context authorized an unregistered caller");
    Check(!LegacyRewriteOwner::Acquire(nullptr, &one), "null caller accepted");
    int stack = 0;
    Check(!LegacyRewriteOwner::Acquire(&stack, &one), "non-image caller accepted");
    Check(ownerB.Retire(), "second owner retirement");
}
void Shared(Fixture& a, Fixture& b, HWND window) {
    Identity one, two;
    auto ownerA = std::make_unique<LegacyRewriteOwner>();
    LegacyRewriteOwner ownerB;
    ownerA->Bind(&one, {a.module}, window, wake);
    ownerB.Bind(&two, {a.module, b.module}, window, wake);
    const auto before = rejected.load();
    a.probe(false, true);
    Check(rejected == before + 3, "ambiguous shared worker must not guess an owner");
    activeContext = &one;
    Check(a.probe(true, false) == marker && one.requests == 3, "active first owner did not disambiguate shared module");
    activeContext = &two;
    Check(a.probe(true, false) == marker && two.requests == 3, "active second owner did not disambiguate shared module");
    activeContext = nullptr;
    Check(ownerA->Retire(), "first shared owner retirement");
    ownerA.reset();
    const auto retiredBefore = rejected.load();
    a.probe(false, true);
    Check(rejected == retiredBefore + 3, "retired shared owner silently reassigned a worker to the survivor");
    activeContext = &two;
    Check(a.probe(true, false) == marker && two.requests == 6, "retired tombstone blocked explicit surviving identity");
    activeContext = nullptr;
    Check(b.probe(true, true) == marker && two.requests == 9, "private dependency identity changed after peer retirement");
    Check(ownerB.Retire(), "shared surviving owner retirement");
}
void Drain(Fixture& a, HWND window) {
    MSG message{};
    while (PeekMessageW(&message, window, wake, wake, PM_REMOVE)) {}
    Identity identity;
    LegacyRewriteOwner owner;
    owner.Bind(&identity, {a.module}, window, wake);
    {
        std::lock_guard<std::mutex> lock(blockMutex);
        blockNext = true; entered = false; released = false;
    }
    std::thread worker([&] { a.probe(false, false); });
    bool started = false;
    {
        std::unique_lock<std::mutex> lock(blockMutex);
        started = blockCondition.wait_for(lock, std::chrono::seconds(5), [] { return entered; });
    }
    const bool pending = !owner.Retire();
    const bool rejectsNew = !LegacyRewriteOwner::Acquire(reinterpret_cast<void*>(a.probe), &identity);
    {
        std::lock_guard<std::mutex> lock(blockMutex);
        released = true;
    }
    blockCondition.notify_all(); worker.join();
    Check(started && pending && rejectsNew, "retirement must close new registration while retaining an entered worker");
    Check(identity.requests == 1 && owner.Retire(), "worker drain or reset rejection failed");
    Check(PeekMessageW(&message, window, wake, wake, PM_REMOVE) && !PeekMessageW(&message, window, wake, wake, PM_REMOVE),
        "last pending request must post one retirement wake");
}
}
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRewriteFunction(const char*, const char*, void*, int) {
    ++oldCalls;
    return reinterpret_cast<void*>(&Original);
}
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRequestRewriteFunction(
        const void* caller, const char* module, const char* function, void*, int ordinal) {
    if (!module || std::strcmp(module, "kernel32.dll") || !function || std::strcmp(function, "GetTickCount") || ordinal != -1)
        ++badArguments;
    auto lease = LegacyRewriteOwner::Acquire(caller, activeContext);
    if (!lease) { ++rejected; return nullptr; }
    ++accepted;
    ++static_cast<Identity*>(lease.Context())->requests;
    {
        std::unique_lock<std::mutex> lock(blockMutex);
        if (blockNext) {
            blockNext = false; entered = true; blockCondition.notify_all();
            blockCondition.wait(lock, [] { return released; });
        }
    }
    return reinterpret_cast<void*>(&Original);
}
int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 4, "provider and two caller DLLs required");
        const auto provider = LoadLibraryW(argv[1]);
        Check(provider != nullptr, "provider load");
        {
            Fixture a(argv[2]), b(argv[3]);
            const auto window = CreateWindowExW(0, L"STATIC", L"rewrite-owner-test", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
            Check(window != nullptr, "retirement wake window");
            Basic(a, b, window); Shared(a, b, window); Drain(a, window);
            Identity fresh;
            LegacyRewriteOwner owner;
            owner.Bind(&fresh, {a.module}, window, wake);
            Check(a.probe(true, true) == marker && fresh.requests == 3, "old generation tombstones survived all owner detachments");
            Check(owner.Retire() && badArguments == 0 && oldCalls == 0, "new bridge argument or precedence contract");
            DestroyWindow(window);
        }
        Check(FreeLibrary(provider) && !GetModuleHandleW(L"MMDPlugin.dll"), "owner registration pinned the provider");
        std::cout << "PASS " << checks << " rewrite ownership checks; " << accepted << " accepted and " << rejected << " rejected reference requests\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
