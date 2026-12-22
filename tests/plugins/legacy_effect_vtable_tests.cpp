#define MMDPLUGIN_D3DX9_HOOK
#include "../../../refs/mmd_plugin.h"
#include "legacy_effect_vtable.hpp"
#include <atomic>
#include <array>
#include <map>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <type_traits>

extern "C" {
__declspec(dllimport) bool __cdecl MMSRegisterLegacyEffectOwner(void*, const HMODULE*, size_t, HWND, UINT);
__declspec(dllimport) bool __cdecl MMSRetireLegacyEffectOwner(void*);
__declspec(dllimport) bool __cdecl MMSForgetLegacyEffectOwner(void*);
__declspec(dllimport) bool __cdecl MMSLegacyEffectOwnerPending(void*);
__declspec(dllimport) void* __cdecl MMSInstallLegacyEffectHook(ID3DXEffect*, unsigned, void*, const void*);
__declspec(dllimport) bool __cdecl MMSSetLegacyEffectOwnerCallbacks(void*,
    mikumikustudio::legacy_mmd_plugin::EffectHookOwner::BeginCallback,
    mikumikustudio::legacy_mmd_plugin::EffectHookOwner::EndCallback);
}
namespace {
void Check(bool value, const char* label) { if (!value) throw std::runtime_error(label); }
unsigned calls[79]{};
template<class R> R Value(unsigned n) {
    if constexpr (std::is_pointer_v<R>) return reinterpret_cast<R>(static_cast<uintptr_t>(n));
    else return R(n);
}
#define MMS_EFFECT_METHOD(slot, name, result, parameters) \
    result WINAPI Original##name parameters { return Value<result>(slot + 100); } \
    result WINAPI Other##name parameters { return Value<result>(slot + 200); } \
    result WINAPI Replace##name parameters { ++calls[slot]; return Value<result>(slot + 300); }
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
void* const firstTable[] = {
#define MMS_EFFECT_METHOD(slot, name, result, parameters) reinterpret_cast<void*>(&Original##name),
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
};
void* const secondTable[] = {
#define MMS_EFFECT_METHOD(slot, name, result, parameters) reinterpret_cast<void*>(&Other##name),
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
};
struct Effect { void* const* table; ID3DXEffect* Get() { return reinterpret_cast<ID3DXEffect*>(this); } };
template<class T> T Argument() {
    if constexpr (std::is_reference_v<T>) { static std::remove_cv_t<std::remove_reference_t<T>> value{}; return value; }
    else return T{};
}
template<class F> struct Invoke;
template<class R, class... Args> struct Invoke<R(WINAPI*)(ID3DXEffect*, Args...)> {
    static R Run(void* entry, ID3DXEffect* effect) {
        return reinterpret_cast<R(WINAPI*)(ID3DXEffect*, Args...)>(entry)(effect, Argument<Args>()...);
    }
};
void* Current(Effect& effect, unsigned slot) {
    // Force a runtime read: the test deliberately modifies a const image table.
    return reinterpret_cast<void* const volatile*>(effect.table)[slot];
}
int ownerA = 0, ownerB = 0;
unsigned boundaryBegins = 0, boundaryEnds = 0;
void* rejectBoundary = nullptr;
bool rejectCompletion = false;
std::vector<int> boundaryOrder;
bool __cdecl BeginBoundary(void* token, void** cookie) {
    ++boundaryBegins; boundaryOrder.push_back(token == &ownerA ? 1 : 2);
    Check(!MMSLegacyEffectOwnerPending(token), "boundary runs outside owner registry lock");
    *cookie = token;
    return rejectBoundary != token;
}
bool __cdecl EndBoundary(void* cookie, bool accept) {
    ++boundaryEnds; boundaryOrder.push_back(cookie == &ownerA ? -1 : -2);
    (void)MMSLegacyEffectOwnerPending(cookie);
    return accept && !rejectCompletion;
}
void BindBoundary(void* token) {
    Check(MMSSetLegacyEffectOwnerCallbacks(token, BeginBoundary, EndBoundary), "bind callback boundary");
    Check(!MMSSetLegacyEffectOwnerCallbacks(token, BeginBoundary, EndBoundary), "callback boundary cannot be replaced");
}
std::atomic<bool> entered{false}, resume{false};
HRESULT WINAPI Blocking(ID3DXEffect*, D3DXEFFECT_DESC*) {
    entered.store(true);
    while (!resume.load()) Sleep(1);
    return S_FALSE;
}
HRESULT WINAPI Throwing(ID3DXEffect*, D3DXEFFECT_DESC*) { throw std::runtime_error("foreign hook failure"); }
HRESULT WINAPI StopInside(ID3DXEffect*, D3DXEFFECT_DESC*) {
    Check(!MMSRetireLegacyEffectOwner(&ownerA), "in-hook retirement must wait for its frame");
    Check(!MMSForgetLegacyEffectOwner(&ownerA), "in-hook forget rejected");
    return S_FALSE;
}
void Register(void* token, HMODULE module) {
    Check(MMSRegisterLegacyEffectOwner(token, &module, 1, nullptr, 0), "register owner");
}
using ModuleQuery = BOOL(WINAPI*)(DWORD, LPCWSTR, HMODULE*);
ModuleQuery nativeModuleQuery = nullptr;
HANDLE queryReady = nullptr, queryDone = nullptr;
std::atomic<bool> queryIntercepted{false};
DWORD queryWait = WAIT_FAILED;
const void* queryAddress = nullptr;
DWORD queryFlags = 0;
BOOL WINAPI ObserveModuleQuery(DWORD flags, LPCWSTR address, HMODULE* result) {
    if (flags == queryFlags && (!queryAddress || address == reinterpret_cast<LPCWSTR>(queryAddress)) &&
            !queryIntercepted.exchange(true)) {
        SetEvent(queryReady);
        // A bounded probe, not an intentional process deadlock: on the old
        // implementation this times out, then lets installation finish so the
        // registry reader can drain and the test can report a normal failure.
        queryWait = WaitForSingleObject(queryDone, 1000);
    }
    return nativeModuleQuery(flags, address, result);
}
class ModuleQueryImportProbe {
    void** slot_ = nullptr;
public:
    ModuleQueryImportProbe() {
        const auto module = GetModuleHandleW(L"MMDPlugin.dll");
        Check(module != nullptr, "provider loaded for IAT probe");
        auto* image = reinterpret_cast<unsigned char*>(module);
        const auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image);
        const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(image + dos->e_lfanew);
        auto* imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
        for (; imports->Name && !slot_; ++imports) {
            if (!imports->OriginalFirstThunk) continue;
            auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(image + imports->OriginalFirstThunk);
            auto* addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(image + imports->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++addresses) {
                if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
                const auto* name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(image + names->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(name->Name), "GetModuleHandleExW") == 0) {
                    slot_ = reinterpret_cast<void**>(&addresses->u1.Function);
                    break;
                }
            }
        }
        Check(slot_ != nullptr, "provider module-query import");
        DWORD old = 0;
        Check(VirtualProtect(slot_, sizeof(void*), PAGE_READWRITE, &old) != FALSE, "IAT probe protection");
        nativeModuleQuery = reinterpret_cast<ModuleQuery>(InterlockedExchangePointer(slot_, reinterpret_cast<void*>(&ObserveModuleQuery)));
        DWORD ignored = 0; VirtualProtect(slot_, sizeof(void*), old, &ignored);
    }
    ~ModuleQueryImportProbe() {
        if (!slot_) return;
        DWORD old = 0, ignored = 0;
        if (VirtualProtect(slot_, sizeof(void*), PAGE_READWRITE, &old)) {
            InterlockedExchangePointer(slot_, reinterpret_cast<void*>(nativeModuleQuery));
            VirtualProtect(slot_, sizeof(void*), old, &ignored);
        }
    }
};
void LoaderLock(const wchar_t* fixturePath) {
    Register(&ownerA, GetModuleHandleW(nullptr));
    Effect effect{firstTable};
    bool gatesPassed = true;
    const auto gate = [&](const char* label, const void* address, DWORD flags) {
        queryReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        queryDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        Check(queryReady && queryDone, "loader probe events");
        queryAddress = address; queryFlags = flags;
        queryIntercepted.store(false); queryWait = WAIT_FAILED;
        bool queriedRetiring = true;
        mmp::HookEffectGetDescPF original = nullptr;
        {
            ModuleQueryImportProbe imports;
            std::thread reader([&] {
                WaitForSingleObject(queryReady, INFINITE);
                queriedRetiring = MMSLegacyEffectOwnerPending(&ownerA);
                SetEvent(queryDone);
            });
            original = mmp::HookEffectGetDesc(effect.Get(), &ReplaceHookEffectGetDesc);
            SetEvent(queryReady);
            reader.join();
        }
        CloseHandle(queryReady); CloseHandle(queryDone);
        std::printf("module-query gate %s: observed=%d wait=%lu retiring=%d\n", label,
            int(queryIntercepted.load()), queryWait, int(queriedRetiring));
        gatesPassed &= original == &OriginalHookEffectGetDesc && queryIntercepted.load() &&
            queryWait == WAIT_OBJECT_0 && !queriedRetiring;
    };
    gate("original", reinterpret_cast<void*>(&OriginalHookEffectGetDesc), GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN);
    gate("provider", reinterpret_cast<void*>(&MMSInstallLegacyEffectHook), GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN);
    gate("table", firstTable, GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN);
    gate("replacement", reinterpret_cast<void*>(&ReplaceHookEffectGetDesc), GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS);
    gate("caller", nullptr, GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT);
    const auto other = LoadLibraryW(fixturePath);
    Check(other != nullptr, "detach fixture loaded");
    const auto callback = reinterpret_cast<mmp::HookEffectGetDescPF>(GetProcAddress(other, "MMSFixtureDescriptionCallback"));
    const auto arm = reinterpret_cast<void(__cdecl*)(void*, unsigned*)>(GetProcAddress(other, "MMSFixtureSetDetachQuery"));
    Check(callback && arm, "detach fixture exports");
    unsigned detachResult = 0;
    arm(&ownerA, &detachResult);
    Check(mmp::HookEffectGetDesc(effect.Get(), callback) != nullptr, "foreign callback lease");
    Check(FreeLibrary(other) && GetModuleHandleW(fixturePath), "only callback lease retains fixture");
    Check(mmp::HookEffectGetDesc(effect.Get(), &ReplaceHookEffectGetDesc) != nullptr, "supersede callback and run DLL detach");
    Check(detachResult == 1 && !GetModuleHandleW(fixturePath), "DllMain queries registry during final callback lease release");
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "loader probe cleanup");
    std::printf("DLL detach query=%u\n", detachResult);
    Check(gatesPassed, "module lookup must not hold the registry mutex");
}
void Synthetic(const wchar_t* fixturePath) {
    const auto self = GetModuleHandleW(nullptr);
    const auto otherPlugin = LoadLibraryW(fixturePath);
    Check(otherPlugin != nullptr, "load second plugin module");
    const auto callerB = GetProcAddress(otherPlugin, "MMSFixtureDescriptionCallback");
    Check(callerB != nullptr, "second plugin callback");
    Register(&ownerA, self);
    Register(&ownerB, otherPlugin);
    BindBoundary(&ownerA); BindBoundary(&ownerB);
    Effect first{firstTable}, shared{firstTable}, second{secondTable};
    int sharedClient = 0;
    Register(&sharedClient, otherPlugin);
    Check(!MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(&ReplaceHookEffectGetDesc), callerB),
          "ambiguous helper cannot install for another owner");
    Check(!MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(callerB), &ownerA) &&
          Current(first, 3) == reinterpret_cast<void*>(&OriginalHookEffectGetDesc),
          "ambiguous helper cannot supply unowned code");
    Check(MMSRetireLegacyEffectOwner(&sharedClient) && MMSForgetLegacyEffectOwner(&sharedClient),
          "remove just one shared dependency owner");
    unsigned checked = 0;
#define MMS_EFFECT_METHOD(slot, name, result, parameters) { \
    using F = mmp::name##PF; \
    const auto original = mmp::name(first.Get(), &Replace##name); \
    Check(original == &Original##name, "first original signature/address"); \
    Check(Invoke<F>::Run(Current(first, slot), first.Get()) == Value<result>(slot + 300), "typed dispatch"); \
    Check(Invoke<F>::Run(Current(shared, slot), shared.Get()) == Value<result>(slot + 300), "shared table dispatch"); \
    Check(mmp::name(first.Get(), &Replace##name) == original, "repeat returns first"); \
    Check(mmp::name(second.Get(), &Replace##name) == original, "distinct table returns first"); \
    Check(Invoke<F>::Run(Current(second, slot), second.Get()) == Value<result>(slot + 300), "second table dispatch"); \
    Check(mmp::name(second.Get(), nullptr) == original && Current(second, slot) == nullptr, "null replacement"); \
    Check(mmp::name(second.Get(), &Replace##name) == original, "restore after null"); \
    Check(calls[slot] == 3, "one replacement per invocation"); \
    ++checked; }
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
    Check(boundaryBegins == 79 * 3 && boundaryEnds == boundaryBegins, "all 79 typed callback boundaries balanced");
    // A second package replaces one shared slot. Removing the earlier owner
    // leaves this package live; removing the last restores each table's own body.
    Check(MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(callerB), callerB)
        == reinterpret_cast<void*>(&OriginalHookEffectGetDesc), "second owner install");
    Check(MMSRetireLegacyEffectOwner(&ownerA), "retire first owner");
    Check(MMSForgetLegacyEffectOwner(&ownerA), "forget first owner");
    Check(first.Get()->GetDesc(nullptr) == 203, "second owner survives");
    Check(second.Get()->GetDesc(nullptr) == 203, "second table own baseline restored");
    Check(MMSRetireLegacyEffectOwner(&ownerB) && MMSForgetLegacyEffectOwner(&ownerB), "retire second owner");
#define MMS_EFFECT_METHOD(slot, name, result, parameters) \
    Check(Current(first, slot) == reinterpret_cast<void*>(&Original##name), "first restoration"); \
    Check(Current(second, slot) == reinterpret_cast<void*>(&Other##name), "second restoration");
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
    Register(&ownerA, self); Register(&ownerB, otherPlugin);
    BindBoundary(&ownerA); BindBoundary(&ownerB);
    Check(MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(&ReplaceHookEffectGetDesc), callerB),
        "cross-owner boundary installation");
    boundaryOrder.clear();
    Check(first.Get()->GetDesc(nullptr) == 303 && boundaryOrder == std::vector<int>({2, 1, -1, -2}),
        "cross-owner boundaries enter forward and leave reverse");
    rejectBoundary = &ownerA; boundaryOrder.clear();
    Check(first.Get()->GetDesc(nullptr) == 103 && boundaryOrder == std::vector<int>({2, 1, -2}) &&
          !MMSLegacyEffectOwnerPending(&ownerA) && !MMSLegacyEffectOwnerPending(&ownerB),
          "refused nested boundary unwinds prior boundary and forwards native body without retiring owners");
    rejectBoundary = nullptr; rejectCompletion = true; boundaryOrder.clear();
    Check(first.Get()->GetDesc(nullptr) == 303 && boundaryOrder == std::vector<int>({2, 1, -1, -2}) &&
          MMSLegacyEffectOwnerPending(&ownerA) && MMSLegacyEffectOwnerPending(&ownerB),
          "failed completion retains native return and retires both owners");
    rejectCompletion = false;
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "boundary code owner cleanup");
    Check(MMSRetireLegacyEffectOwner(&ownerB) && MMSForgetLegacyEffectOwner(&ownerB), "boundary installer cleanup");
    Register(&ownerA, self);
    Check(mmp::HookEffectGetDesc(first.Get(), &Blocking) == &OriginalHookEffectGetDesc, "restart original persists");
    auto cached = reinterpret_cast<mmp::HookEffectGetDescPF>(Current(first, 3));
    std::thread worker([&] { Check(first.Get()->GetDesc(nullptr) == S_FALSE, "worker result"); });
    for (unsigned i = 0; i < 5000 && !entered.load(); ++i) Sleep(1);
    Check(entered.load(), "worker entered");
    Check(mmp::HookEffectGetDesc(first.Get(), &ReplaceHookEffectGetDesc) == &OriginalHookEffectGetDesc &&
        first.Get()->GetDesc(nullptr) == 303, "replacement takes effect while superseded call finishes");
    Check(!MMSRetireLegacyEffectOwner(&ownerA), "active worker retirement deferred");
    Check(Current(first, 3) == reinterpret_cast<void*>(&OriginalHookEffectGetDesc), "restore before drain");
    Check(!MMSForgetLegacyEffectOwner(&ownerA), "active worker prevents forgetting");
    Check(cached(first.Get(), nullptr) == 103, "cached dispatcher forwards after retirement");
    resume.store(true); worker.join();
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "worker drained");
    Register(&ownerA, self);
    mmp::HookEffectGetDesc(first.Get(), &StopInside);
    Check(first.Get()->GetDesc(nullptr) == S_FALSE, "stop inside hook returns");
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "in-hook stop drained");
    Register(&ownerA, self);
    mmp::HookEffectGetDesc(first.Get(), &Throwing);
    Check(first.Get()->GetDesc(nullptr) == E_FAIL, "exception contained");
    Check(MMSLegacyEffectOwnerPending(&ownerA), "exception schedules retirement");
    Check(first.Get()->GetDesc(nullptr) == 103, "failed callback no longer admitted");
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "exception cleanup");
    for (int order = 0; order < 2; ++order) {
        Register(&ownerA, self);
        Register(&ownerB, otherPlugin);
        entered.store(false); resume.store(false);
        Check(MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(&Blocking), callerB)
            == reinterpret_cast<void*>(&OriginalHookEffectGetDesc), "cross-package callback install");
        HRESULT crossResult = E_FAIL;
        std::thread crossWorker([&] { crossResult = first.Get()->GetDesc(nullptr); });
        for (unsigned i = 0; i < 5000 && !entered.load(); ++i) Sleep(1);
        const bool crossEntered = entered.load();
        const bool replacementInstalled = MMSInstallLegacyEffectHook(first.Get(), 3,
            reinterpret_cast<void*>(callerB), callerB) != nullptr;
        const bool firstWaited = !MMSRetireLegacyEffectOwner(order ? &ownerB : &ownerA);
        const bool reinstallRejected = !MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(&Blocking), callerB);
        const bool secondWaited = !MMSRetireLegacyEffectOwner(order ? &ownerA : &ownerB);
        const bool callbackOwnerRetained = !MMSForgetLegacyEffectOwner(&ownerA);
        resume.store(true); crossWorker.join();
        Check(crossEntered && replacementInstalled && crossResult == S_FALSE, "superseded cross-package callback ran to completion");
        Check(firstWaited && callbackOwnerRetained && secondWaited && reinstallRejected,
            "both packages wait in either order; retired code cannot be installed again");
        Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "cross callback owner drained");
        Check(MMSRetireLegacyEffectOwner(&ownerB) && MMSForgetLegacyEffectOwner(&ownerB), "cross installer drained");
    }
    Register(&ownerA, self); Register(&ownerB, otherPlugin);
    Check(MMSInstallLegacyEffectHook(first.Get(), 3, reinterpret_cast<void*>(&Throwing), callerB), "cross exception install");
    Check(first.Get()->GetDesc(nullptr) == E_FAIL && MMSLegacyEffectOwnerPending(&ownerA) &&
        MMSLegacyEffectOwnerPending(&ownerB), "cross exception retires both dependent packages");
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "exception callback owner drained");
    Check(MMSRetireLegacyEffectOwner(&ownerB) && MMSForgetLegacyEffectOwner(&ownerB), "exception installer drained");
    Register(&ownerA, self); Register(&ownerB, otherPlugin);
    mmp::HookEffectGetDesc(first.Get(), &ReplaceHookEffectGetDesc);
    mmp::HookEffectGetDesc(first.Get(), reinterpret_cast<mmp::HookEffectGetDescPF>(callerB));
    Check(MMSRetireLegacyEffectOwner(&ownerB) && MMSForgetLegacyEffectOwner(&ownerB), "replacement dependency retires");
    const auto afterDependencyStop = first.Get()->GetDesc(nullptr);
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "superseded owner retires");
    Register(&ownerA, self);
    mmp::HookEffectGetDesc(first.Get(), reinterpret_cast<mmp::HookEffectGetDescPF>(callerB));
    for (unsigned i = 0; i < 256; ++i) mmp::HookEffectGetDesc(first.Get(), &ReplaceHookEffectGetDesc);
    Check(FreeLibrary(otherPlugin), "release external module reference");
    const bool supersededModuleReleased = GetModuleHandleW(fixturePath) == nullptr;
    Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "repeated replacement cleanup");
    std::printf("superseded callback result=%ld (expected 103), module released before installer stop=%d\n",
        afterDependencyStop, int(supersededModuleReleased));
    Check(afterDependencyStop == 103, "a superseded callback must never become active again");
    Check(supersededModuleReleased, "superseded callbacks must not retain unused modules");
    std::printf("PASS: %u typed methods, shared/distinct vtables, two modules, cross-package ownership, worker drain, cached entry, reentrant stop, exception\n", checked);
}
std::map<void**, std::array<void*, 79>> realBodies;
std::array<unsigned, 79> realCalls{};
std::array<void*, 79> firstReturns{};
template<unsigned Slot, class F> struct Forward;
template<unsigned Slot, class R, class... Args>
struct Forward<Slot, R(WINAPI*)(ID3DXEffect*, Args...)> {
    static R WINAPI Call(ID3DXEffect* effect, Args... args) {
        const auto body = realBodies.at(*reinterpret_cast<void***>(effect))[Slot];
        ++realCalls[Slot];
        // Do not touch effect after Release: this call may delete it.
        return reinterpret_cast<R(WINAPI*)(ID3DXEffect*, Args...)>(body)(effect, args...);
    }
};
void Real() {
    const auto window = CreateWindowExW(0, L"STATIC", L"effect probe", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    Check(window != nullptr, "window");
    auto* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    Check(d3d != nullptr, "D3D9");
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD; parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = 64; parameters.BackBufferHeight = 64; parameters.BackBufferFormat = D3DFMT_UNKNOWN;
    IDirect3DDevice9* device = nullptr;
    Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
        &parameters, &device)), "real device");
    wchar_t path[MAX_PATH]; GetSystemDirectoryW(path, MAX_PATH);
    for (const auto version : {43, 32}) {
        const auto compiler = LoadLibraryW((std::wstring(path) + L"\\d3dx9_" + std::to_wstring(version) + L".dll").c_str());
        Check(compiler != nullptr, "D3DX module");
        const auto create = reinterpret_cast<decltype(&D3DXCreateEffect)>(GetProcAddress(compiler, "D3DXCreateEffect"));
        const auto createPool = reinterpret_cast<decltype(&D3DXCreateEffectPool)>(GetProcAddress(compiler, "D3DXCreateEffectPool"));
        Check(create && createPool, "effect and pool compiler exports");
        constexpr char source[] = "float Value; technique Test { pass P {} }";
        ID3DXEffectPool* pool = nullptr;
        Check(SUCCEEDED(createPool(&pool)) && pool, "effect pool");
        ID3DXEffect *first = nullptr, *second = nullptr;
        Check(SUCCEEDED(create(device, source, sizeof(source)-1, nullptr, nullptr, 0, pool, &first, nullptr)), "first effect");
        Check(SUCCEEDED(create(device, source, sizeof(source)-1, nullptr, nullptr, 0, pool, &second, nullptr)), "second effect");
        auto** table = *reinterpret_cast<void***>(first);
        auto& bodies = realBodies[table];
        std::copy_n(table, 79, bodies.begin());
        realCalls.fill(0);
        Register(&ownerA, GetModuleHandleW(nullptr));
        const auto scopesBefore = boundaryBegins;
        BindBoundary(&ownerA);
#define MMS_EFFECT_METHOD(slot, name, result, parameters) { \
        const auto previous = reinterpret_cast<void*>(mmp::name(first, &Forward<slot, mmp::name##PF>::Call)); \
        if (version == 43) firstReturns[slot] = bodies[slot]; \
        Check(previous == firstReturns[slot], "cross-version first function return"); }
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
        D3DXEFFECT_DESC a{}, b{};
        Check(SUCCEEDED(first->GetDesc(&a)) && SUCCEEDED(second->GetDesc(&b)), "real shared calls");
        Check(realCalls[3] == 2 && a.Techniques == 1 && b.Techniques == 1, "real effect descriptors");
        IUnknown* unknown = nullptr;
        Check(SUCCEEDED(first->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&unknown))) && unknown,
            "QueryInterface result survives dispatch");
        unknown->Release();
        const auto retained = first->AddRef();
        Check(first->Release() + 1 == retained, "AddRef/Release preserve counts");
        IDirect3DDevice9* returnedDevice = nullptr;
        Check(SUCCEEDED(first->GetDevice(&returnedDevice)) && returnedDevice == device, "GetDevice identity");
        returnedDevice->Release();
        ID3DXEffectPool* returnedPool = nullptr;
        Check(SUCCEEDED(first->GetPool(&returnedPool)) && returnedPool == pool, "GetPool identity");
        returnedPool->Release();
        const auto parameter = first->GetParameterByName(nullptr, "Value");
        Check(parameter && SUCCEEDED(first->SetFloat(parameter, 1.25f)), "real parameter");
        float value = 0;
        Check(SUCCEEDED(first->GetFloat(parameter, &value)) && value == 1.25f, "real parameter read");
        ID3DXEffect* clone = nullptr;
        Check(SUCCEEDED(first->CloneEffect(device, &clone)) && clone, "real clone output");
        Check(SUCCEEDED(clone->GetDesc(&b)) && b.Techniques == 1, "clone uses shared hooked table");
        Check(SUCCEEDED(clone->SetFloat("Value", 3.5f)) && SUCCEEDED(clone->GetFloat("Value", &value)) && value == 3.5f,
            "clone parameter works");
        Check(SUCCEEDED(first->GetFloat(parameter, &value)) && value == 1.25f, "unshared clone parameter isolation");
        Check(SUCCEEDED(first->BeginParameterBlock()), "begin parameter block");
        Check(SUCCEEDED(first->SetFloat(parameter, 6.25f)), "record parameter block");
        const auto block = first->EndParameterBlock();
        Check(block && SUCCEEDED(first->ApplyParameterBlock(block)), "apply parameter block handle");
        Check(SUCCEEDED(first->GetFloat(parameter, &value)) && value == 6.25f, "parameter block value");
        Check(SUCCEEDED(first->DeleteParameterBlock(block)), "delete parameter block");
        const float raw = 7.25f;
        Check(SUCCEEDED(first->SetRawValue(parameter, &raw, 0, sizeof(raw))) &&
            SUCCEEDED(first->GetFloat(parameter, &value)) && value == raw, "raw value offset and byte count");
        const auto technique = first->GetTechniqueByName("Test");
        Check(technique && SUCCEEDED(first->SetTechnique(technique)), "select technique");
        UINT passes = 0;
        Check(SUCCEEDED(first->Begin(&passes, 0)) && passes == 1, "begin effect pass count");
        Check(SUCCEEDED(first->BeginPass(0)) && SUCCEEDED(first->CommitChanges()) &&
            SUCCEEDED(first->EndPass()) && SUCCEEDED(first->End()), "pass lifecycle");
        Check(clone->Release() == 0, "hooked clone final Release");
        Check(SUCCEEDED(first->OnLostDevice()) && SUCCEEDED(second->OnLostDevice()), "lost-device forwarding");
        Check(SUCCEEDED(device->Reset(&parameters)), "actual device reset");
        Check(SUCCEEDED(first->OnResetDevice()) && SUCCEEDED(second->OnResetDevice()), "reset forwarding");
        Check(first->Release() == 0 && second->Release() == 0, "hooked final Releases");
        // No original Effect survives. A new instance must still dispatch, and
        // retiring the package must restore the table independently of them.
        ID3DXEffect* fresh = nullptr;
        Check(SUCCEEDED(create(device, source, sizeof(source)-1, nullptr, nullptr, 0, pool, &fresh, nullptr)) && fresh,
            "new effect after all hooked instances released");
        Check(SUCCEEDED(fresh->GetDesc(&b)), "new instance hook");
        Check(MMSRetireLegacyEffectOwner(&ownerA) && MMSForgetLegacyEffectOwner(&ownerA), "real owner retirement");
        const auto before = realCalls;
        Check(SUCCEEDED(fresh->GetDesc(&b)) && b.Techniques == 1 && fresh->Release() == 0,
            "restored new instance and final release");
        Check(before == realCalls, "retired callbacks no longer entered");
        Check(boundaryBegins > scopesBefore && boundaryBegins == boundaryEnds,
            "real D3DX callback boundaries survive CloneEffect and final Release");
        for (const unsigned required : {0u, 1u, 2u, 3u, 9u, 13u, 30u, 31u, 57u, 58u, 63u, 64u, 65u, 66u, 67u,
                68u, 69u, 70u, 73u, 74u, 75u, 76u, 77u, 78u})
            Check(realCalls[required] > 0, "real method coverage");
        std::printf("PASS: real D3DX%d typed methods, CloneEffect, final Release, parameter blocks, actual reset, fresh instance and restore\n", version);
        pool->Release(); FreeLibrary(compiler);
    }
    device->Release(); d3d->Release(); DestroyWindow(window);
}
}
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 3 && std::wcscmp(argv[1], L"loader-lock") == 0) { LoaderLock(argv[2]); return 0; }
        Check(argc == 2, "expected real or fixture DLL argument");
        if (std::wcscmp(argv[1], L"real") == 0) Real(); else Synthetic(argv[1]); return 0; }
    catch (const std::exception& error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
