#include "legacy_rewrite_owner.hpp"
#include <iostream>
#include <stdexcept>
#include <thread>
#include <atomic>

using Owner = mikumikustudio::plugins::LegacyRewriteOwner;
namespace {
unsigned checks = 0;
constexpr UINT wakeA = WM_APP + 0x511, wakeB = WM_APP + 0x512;
Owner::Target captured;
bool captureNext = false;
DWORD WINAPI Original() { return 999; }
void Check(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
using Body = DWORD(WINAPI*)(DWORD, HANDLE, HANDLE, BOOL);
using Reenter = DWORD(WINAPI*)(void(__cdecl*)(void*), void*);
struct Fixture {
    HMODULE module;
    DWORD(__cdecl* probe)(bool, bool);
    Body body;
    Reenter reenter;
    DWORD(WINAPI* setError)(DWORD);
    explicit Fixture(const wchar_t* path) : module(LoadLibraryW(path)) {
        Check(module != nullptr, "execution fixture load");
        probe = reinterpret_cast<decltype(probe)>(GetProcAddress(module, "CallerProbe"));
        body = reinterpret_cast<Body>(GetProcAddress(module, "CallerExecute"));
        reenter = reinterpret_cast<Reenter>(GetProcAddress(module, "CallerReenter"));
        setError = reinterpret_cast<decltype(setError)>(GetProcAddress(module, "CallerSetError"));
        Check(probe && body && reenter && setError, "execution fixture exports");
    }
    ~Fixture() { if (module) FreeLibrary(module); }
};
struct Event {
    HANDLE value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Event() { Check(value != nullptr, "event creation"); }
    ~Event() { CloseHandle(value); }
};
bool Wake(HWND window, UINT message) {
    MSG value{};
    return PeekMessageW(&value, window, message, message, PM_REMOVE) != FALSE;
}
bool Loaded(const void* address) {
    HMODULE module = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(address), &module) != FALSE;
}
void Reference(Fixture& a, HWND window) {
    int context = 1;
    Owner owner; owner.Bind(&context, {a.module}, window, wakeA);
    captureNext = true;
    a.probe(false, false);
    Check(captured && !captureNext, "actual reference request did not capture replacement ownership");
    auto execution = captured.Enter();
    Check(execution && execution.Context() == &context, "reference execution lease context");
    Check(reinterpret_cast<DWORD(WINAPI*)()>(execution.Function())() == 99, "actual DLL replacement result");
    auto moved = std::move(execution);
    Check(!execution && moved && !owner.Retire() && !captured.Enter(), "same-owner execution must count once and close on retirement");
    captured = {}; // The execution lease, not this external handle, owns the pin.
    Check(reinterpret_cast<DWORD(WINAPI*)()>(moved.Function())() == 99, "entered call lost storage after target handle release");
    moved = {};
    Check(owner.Retire() && Wake(window, wakeA) && !Wake(window, wakeA), "same owner was double-counted or failed to drain");
}
void Worker(Fixture& a, Fixture& b, HWND window) {
    int contextA = 2, contextB = 3;
    Owner ownerA, ownerB;
    ownerA.Bind(&contextA, {a.module}, window, wakeA);
    ownerB.Bind(&contextB, {b.module}, window, wakeB);
    auto request = Owner::Acquire(reinterpret_cast<void*>(a.probe));
    auto target = Owner::Capture(request, reinterpret_cast<void*>(b.body));
    Check(target && target.Uses(&contextA) && target.Uses(&contextB) && !target.Uses(nullptr),
          "both owning packages must be able to withdraw a cross-package endpoint");
    Event entered, released;
    std::atomic<DWORD> result{0};
    std::thread worker([copy = target, &result, &entered, &released]() mutable {
        auto execution = copy.Enter();
        copy = {};
        if (execution) result = reinterpret_cast<Body>(execution.Function())(7, entered.value, released.value, FALSE);
    });
    const bool running = WaitForSingleObject(entered.value, 5000) == WAIT_OBJECT_0;
    const bool installerPending = !ownerA.Retire(), codePending = !ownerB.Retire();
    const bool newCallsRejected = !target.Enter();
    target = {};
    SetEvent(released.value); worker.join();
    Check(running && installerPending && codePending && newCallsRejected && result == 107,
        "both owning sessions must survive an actual blocked DLL call");
    Check(ownerB.Retire() && !ownerA.Retire(), "request and execution counts must drain independently");
    Check(Wake(window, wakeB) && !Wake(window, wakeB) && !Wake(window, wakeA), "premature/missing cross-owner notification");
    request = {};
    Check(ownerA.Retire() && Wake(window, wakeA) && !Wake(window, wakeA), "final request must finish combined retirement");
}
void UnguardedControl(Fixture& a, Fixture& b, HWND window) {
    int contextA = 20, contextB = 21;
    Owner ownerA, ownerB;
    ownerA.Bind(&contextA, {a.module}, window, wakeA); ownerB.Bind(&contextB, {b.module}, window, wakeB);
    auto request = Owner::Acquire(reinterpret_cast<void*>(a.probe));
    auto pin = Owner::Capture(request, reinterpret_cast<void*>(b.body)); request = {};
    Check(bool(pin), "unguarded control code pin");
    Event entered, released;
    std::thread worker([&] { b.body(0, entered.value, released.value, FALSE); });
    const bool running = WaitForSingleObject(entered.value, 5000) == WAIT_OBJECT_0;
    const bool installerMayRetire = ownerA.Retire(), codeMayRetire = ownerB.Retire();
    SetEvent(released.value); worker.join();
    // Deliberately omit Enter, while retaining all real objects until join.
    // This control demonstrates why a mapped DLL/target alone proves no drain.
    Check(running && installerMayRetire && codeMayRetire, "unguarded control unexpectedly provided execution accounting");
    std::cout << "control: mapped replacement without Enter allowed both sessions to retire during the DLL body\n";
}
void Exception(Fixture& a, Fixture& b, HWND window) {
    int contextA = 4, contextB = 5;
    Owner ownerA, ownerB;
    ownerA.Bind(&contextA, {a.module}, window, wakeA);
    ownerB.Bind(&contextB, {b.module}, window, wakeB);
    auto request = Owner::Acquire(reinterpret_cast<void*>(a.probe));
    auto target = Owner::Capture(request, reinterpret_cast<void*>(b.body));
    request = {};
    bool caught = false;
    try {
        auto execution = target.Enter();
        Check(bool(execution), "throwing replacement enter");
        reinterpret_cast<Body>(execution.Function())(0, nullptr, nullptr, TRUE);
    } catch (int value) { caught = value == 77; }
    Check(caught && ownerA.Retire() && ownerB.Retire() && !target.Enter(), "exception leaked execution ownership");
}
struct ReentrantState {
    Owner *first, *second;
    const void* caller;
    const void* expectedContext;
    bool valid = false;
};
void __cdecl RetireInside(void* opaque) {
    auto& state = *static_cast<ReentrantState*>(opaque);
    auto nestedRequest = Owner::Acquire(state.caller);
    state.valid = nestedRequest && nestedRequest.Context() == state.expectedContext &&
        !state.first->Retire() && !state.second->Retire() && !Owner::Acquire(state.caller);
}
void Reentrant(Fixture& a, Fixture& b, HWND window) {
    int contextA = 6, contextB = 7;
    Owner ownerA, ownerB;
    ownerA.Bind(&contextA, {a.module}, window, wakeA); ownerB.Bind(&contextB, {b.module}, window, wakeB);
    auto request = Owner::Acquire(reinterpret_cast<void*>(a.probe));
    auto target = Owner::Capture(request, reinterpret_cast<void*>(b.reenter)); request = {};
    ReentrantState state{&ownerA, &ownerB, reinterpret_cast<void*>(b.probe), &contextB};
    {
        auto execution = target.Enter();
        Check(execution && reinterpret_cast<Reenter>(execution.Function())(RetireInside, &state) == 123 && state.valid,
            "replacement reentry deadlocked or retired an in-flight owner");
    }
    Check(ownerA.Retire() && ownerB.Retire() && Wake(window, wakeA) && Wake(window, wakeB), "reentrant execution did not drain");
}
void ErrorState(Fixture& a, Fixture& b) {
    const auto window = CreateWindowExW(0, L"STATIC", L"error-test", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Check(window != nullptr, "error notification window");
    int contextA = 11, contextB = 12;
    Owner ownerA, ownerB;
    ownerA.Bind(&contextA, {a.module}, window, wakeA);
    ownerB.Bind(&contextB, {b.module}, window, wakeB);
    auto request = Owner::Acquire(reinterpret_cast<void*>(a.probe));
    auto target = Owner::Capture(request, reinterpret_cast<void*>(b.setError)); request = {};
    auto execution = target.Enter();
    Check(bool(execution), "error execution capture");
    // A closed host window makes the deferred notification fail deterministically.
    // The WinAPI result observed by the plugin caller must survive that cleanup.
    Check(DestroyWindow(window) && !ownerA.Retire() && !ownerB.Retire(), "error owner retirement");
    const DWORD expected = 0x1abc23;
    const auto result = reinterpret_cast<decltype(b.setError)>(execution.Function())(expected);
    target = {};
    execution = {};
    const auto actual = GetLastError();
    if (actual != expected) std::cout << "cleanup changed LastError: " << expected << " -> " << actual << '\n';
    Check(result == 0 && actual == expected, "execution cleanup replaced the DLL's Win32 error");
    Check(ownerA.Retire() && ownerB.Retire(), "failed wake prevented execution drain");
}
void Storage(Fixture& a, Fixture& b, HWND window) {
    int contextA = 8, contextB = 9;
    Owner ownerA;
    ownerA.Bind(&contextA, {a.module}, window, wakeA);
    auto ownerB = std::make_unique<Owner>(); ownerB->Bind(&contextB, {b.module}, window, wakeB);
    auto request = Owner::Acquire(reinterpret_cast<void*>(a.probe));
    Check(!Owner::Capture(request, nullptr) && !Owner::Capture(request, reinterpret_cast<void*>(&Original)),
        "unknown replacement ownership was treated as module-only safety");
    auto old = Owner::Capture(request, reinterpret_cast<void*>(b.body));
    Check(bool(old) && ownerB->Retire(), "old generation target capture");
    ownerB.reset();
    contextB = 10; // Deliberately reuse the exact opaque context address.
    auto nextOwner = std::make_unique<Owner>(); nextOwner->Bind(&contextB, {b.module}, window, wakeB);
    auto next = Owner::Capture(request, reinterpret_cast<void*>(b.body));
    Check(!old.Enter() && next.Enter(), "cached target silently acquired a replacement owner generation");
    Check(nextOwner->Retire(), "replacement owner retirement"); nextOwner.reset();
    request = {};
    const auto address = reinterpret_cast<void*>(b.body);
    Check(FreeLibrary(b.module) != FALSE, "fixture release"); b.module = nullptr;
    Check(Loaded(address), "retired target must retain code for its cached handle");
    old = {};
    Check(Loaded(address), "one target released another target's module lease");
    next = {};
    Check(!Loaded(address), "final retired target leaked its module lease");
    Check(ownerA.Retire(), "installer retirement after code unload");
}
}
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyMmdRequestRewriteFunction(
        const void* caller, const char*, const char*, void* replacement, int) {
    auto request = Owner::Acquire(caller);
    if (!request) return nullptr;
    if (captureNext) { captureNext = false; captured = Owner::Capture(request, replacement); }
    return reinterpret_cast<void*>(&Original);
}
int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 4, "provider and two caller DLLs required");
        const auto provider = LoadLibraryW(argv[1]); Check(provider != nullptr, "provider load");
        {
            Fixture a(argv[2]), b(argv[3]);
            const auto window = CreateWindowExW(0, L"STATIC", L"execution-test", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
            Check(window != nullptr, "wake window");
            Reference(a, window); UnguardedControl(a, b, window); Worker(a, b, window);
            Exception(a, b, window); Reentrant(a, b, window); ErrorState(a, b); Storage(a, b, window);
            DestroyWindow(window);
        }
        Check(FreeLibrary(provider) && !GetModuleHandleW(L"MMDPlugin.dll"), "provider remained pinned");
        std::cout << "PASS " << checks << " replacement execution checks: reference capture, two owners, worker drain, exception, reentry, stale generation and module lifetime\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
