#include "legacy_import_rewrite.hpp"
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using mikumikustudio::plugins::LegacyImportRewrite;
namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
constexpr char dependency[] = "legacy_import_rewrite_dependency.dll";
int Replacement(int value) { return value + 100; }
int LaterReplacement(int value) { return value + 200; }
DWORD WINAPI ReplacementPid() { return 1234; }
void* Pointer(int (*function)(int)) { return reinterpret_cast<void*>(function); }
struct Fixture {
    HMODULE module;
    int (*named)(int);
    int (*ordinal)(int);
    DWORD (*pid)();
    explicit Fixture(const wchar_t* path) : module(LoadLibraryExW(std::filesystem::path(path).make_preferred().c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
        if (!module) throw std::runtime_error("cannot load importer fixture: " + std::to_string(GetLastError()));
        named = reinterpret_cast<decltype(named)>(GetProcAddress(module, "InvokeNamed"));
        ordinal = reinterpret_cast<decltype(ordinal)>(GetProcAddress(module, "InvokeOrdinal"));
        pid = reinterpret_cast<decltype(pid)>(GetProcAddress(module, "InvokePid"));
        Check(named && ordinal && pid, "fixture exports");
    }
    ~Fixture() { if (module) FreeLibrary(module); }
    void** Slot() const {
        auto* base = reinterpret_cast<unsigned char*>(module);
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base +
            nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
        for (; desc->Name; ++desc) {
            auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
            for (size_t i = 0; names[i].u1.AddressOfData; ++i) {
                if (IMAGE_SNAP_BY_ORDINAL64(names[i].u1.AddressOfData)) continue;
                auto* item = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
                if (!std::strcmp(item->Name, "NamedValue")) return reinterpret_cast<void**>(base + desc->FirstThunk) + i;
            }
        }
        throw std::runtime_error("fixture named import missing");
    }
};
DWORD Protection(void* value) {
    MEMORY_BASIC_INFORMATION info{};
    Check(VirtualQuery(value, &info, sizeof(info)) != 0, "query protection");
    return info.Protect;
}
struct EditBytes {
    void* address;
    size_t bytes;
    unsigned char original[8];
    EditBytes(void* where, const void* value, size_t size) : address(where), bytes(size) {
        Check(size <= sizeof(original), "edit size");
        std::memcpy(original, address, bytes);
        Write(value);
    }
    void Write(const void* value) {
        DWORD previous = 0, ignored = 0;
        Check(VirtualProtect(address, bytes, PAGE_READWRITE, &previous) != 0, "edit protection");
        std::memcpy(address, value, bytes);
        Check(VirtualProtect(address, bytes, previous, &ignored) != 0, "edit restore protection");
    }
    ~EditBytes() { Write(original); }
};
template<class F> void Reject(F action, const char* message) {
    bool rejected = false;
    try { action(); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected, message);
}
void Basic(Fixture& first, Fixture& second) {
    const auto original = *first.Slot();
    const auto protection = Protection(first.Slot());
    {
        LegacyImportRewrite rewrite({first.module, second.module, first.module},
            "LEGACY_IMPORT_REWRITE_DEPENDENCY.DLL", "NamedValue", Pointer(Replacement));
        Check(rewrite.SlotCount() == 2 && rewrite.Original() == original, "module deduplication and original result");
        Check(first.named(1) == 11 && second.named(1) == 11, "prepare executed a hook");
        Check(rewrite.Install(), "named install");
        Check(first.named(1) == 101 && second.named(1) == 101, "named calls were not redirected");
        Check(reinterpret_cast<int(*)(int)>(rewrite.Original())(1) == 11, "original is not callable");
        Check(first.ordinal(1) == 21 && first.pid() == GetCurrentProcessId(), "unrelated imports changed");
        Check(Protection(first.Slot()) == protection, "IAT protection not restored after install");
        Check(!rewrite.Install(), "same batch installed twice");
    }
    Check(first.named(1) == 11 && second.named(1) == 11, "destructor restoration");
    Check(Protection(first.Slot()) == protection, "IAT protection not restored after teardown");
    {
        LegacyImportRewrite ordinal({first.module, second.module}, dependency, nullptr, Pointer(Replacement), 29);
        Check(ordinal.SlotCount() == 2 && ordinal.Install(), "ordinal-only install");
        Check(first.ordinal(1) == 101 && second.ordinal(1) == 101 && first.named(1) == 11, "ordinal import matching");
        Check(ordinal.Restore() && ordinal.Restore(), "idempotent ordinal restore");
    }
    // A name mismatch must not reinterpret an ordinal as an import-name RVA.
    LegacyImportRewrite wrongCase({first.module}, dependency, "namedvalue", Pointer(Replacement));
    Check(wrongCase.SlotCount() == 0 && wrongCase.Original() == nullptr && !wrongCase.Install(), "case-sensitive function matching");
    LegacyImportRewrite absent({first.module}, "missing.dll", "NamedValue", Pointer(Replacement));
    Check(absent.SlotCount() == 0 && !absent.Install() && absent.Restore(), "missing module result");
    // An ordinal match is accepted even when a function string is also supplied.
    LegacyImportRewrite both({first.module}, dependency, "absent", Pointer(Replacement), 29);
    Check(both.Install() && first.ordinal(1) == 101 && both.Restore(), "ordinal with function string");
}
void Chains(Fixture& first, Fixture& second) {
    auto* original = *first.Slot();
    LegacyImportRewrite lower({first.module}, dependency, "NamedValue", Pointer(Replacement));
    Check(lower.Install(), "lower install");
    LegacyImportRewrite upper({first.module, second.module}, dependency, "NamedValue", Pointer(LaterReplacement));
    Check(upper.Original() == original && upper.Install(), "last image original result");
    Check(!lower.Restore() && first.named(1) == 201, "out-of-order restore overwrote later hook");
    Check(upper.Restore() && first.named(1) == 101 && second.named(1) == 11, "restore lost per-image originals");
    Check(lower.Restore() && first.named(1) == 11, "retry after removing later hook");

    LegacyImportRewrite stale({first.module, second.module}, dependency, "NamedValue", Pointer(Replacement));
    LegacyImportRewrite interference({second.module}, dependency, "NamedValue", Pointer(LaterReplacement));
    Check(interference.Install(), "interference install");
    Check(!stale.Install() && first.named(1) == 11 && second.named(1) == 201, "stale batch partially published");
    Check(interference.Restore() && stale.Install() && stale.Restore(), "retry a rejected plan");
}
void Invalid(Fixture& first) {
    Reject([&] { LegacyImportRewrite r({first.module}, nullptr, "NamedValue", Pointer(Replacement)); }, "null module accepted");
    Reject([&] { LegacyImportRewrite r({first.module}, dependency, nullptr, Pointer(Replacement)); }, "missing name and ordinal accepted");
    Reject([&] { LegacyImportRewrite r({first.module}, dependency, "NamedValue", nullptr); }, "null replacement accepted");
    Reject([&] { LegacyImportRewrite r({first.module}, dependency, nullptr, Pointer(Replacement), 65536); }, "out-of-range ordinal accepted");
    Reject([&] { LegacyImportRewrite r({nullptr}, dependency, "NamedValue", Pointer(Replacement)); }, "null image accepted");
    auto* base = reinterpret_cast<unsigned char*>(first.module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    const LONG badOffset = 0x7fffffff;
    {
        EditBytes edit(&dos->e_lfanew, &badOffset, sizeof(badOffset));
        Reject([&] { LegacyImportRewrite r({first.module}, dependency, "NamedValue", Pointer(Replacement)); }, "out-of-image NT header accepted");
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    auto& imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const DWORD badRva = nt->OptionalHeader.SizeOfImage - 2;
    {
        EditBytes edit(&imports.VirtualAddress, &badRva, sizeof(badRva));
        Reject([&] { LegacyImportRewrite r({first.module}, dependency, "NamedValue", Pointer(Replacement)); }, "out-of-image directory accepted");
    }
    Check(first.named(1) == 11, "invalid plan modified imports");
}
void Concurrent(Fixture& first) {
    LegacyImportRewrite rewrite({first.module}, dependency, "NamedValue", Pointer(Replacement));
    std::atomic<bool> done{false}, bad{false};
    std::atomic<unsigned> calls{0};
    std::thread worker([&] {
        while (!done.load()) {
            const int value = first.named(1);
            if (value != 11 && value != 101) bad = true;
            ++calls;
        }
    });
    bool success = true;
    while (!calls.load()) std::this_thread::yield();
    for (int i = 0; i < 1000; ++i) success = rewrite.Install() && rewrite.Restore() && success;
    done = true;
    worker.join();
    Check(success && !bad && calls > 0 && first.named(1) == 11, "atomic IAT publication with concurrent callers");
}
void Unreadable(Fixture& first) {
    LegacyImportRewrite rewrite({first.module}, dependency, "NamedValue", Pointer(Replacement));
    void** slot = first.Slot();
    DWORD previous = 0, ignored = 0;
    Check(VirtualProtect(slot, sizeof(void*), PAGE_NOACCESS, &previous) != 0, "withdraw IAT page access");
    const bool installed = rewrite.Install();
    Check(VirtualProtect(slot, sizeof(void*), previous, &ignored) != 0, "restore IAT page access");
    Check(!installed && first.named(1) == 11, "unreadable stale plan must not publish");
    Check(rewrite.Install(), "install before temporary page loss");
    Check(VirtualProtect(slot, sizeof(void*), PAGE_NOACCESS, &previous) != 0, "withdraw hooked page access");
    const bool restored = rewrite.Restore();
    Check(VirtualProtect(slot, sizeof(void*), previous, &ignored) != 0, "restore hooked page access");
    Check(!restored && first.named(1) == 101, "unreadable restore discarded ownership");
    Check(rewrite.Restore() && first.named(1) == 11, "restore retry after temporary page loss");
}
void Executable(Fixture& fixture) {
    const DWORD actual = GetCurrentProcessId();
    LegacyImportRewrite rewrite({GetModuleHandleW(nullptr), fixture.module}, "kernel32.dll",
        "GetCurrentProcessId", reinterpret_cast<void*>(ReplacementPid));
    Check(rewrite.SlotCount() == 2 && rewrite.Install(), "EXE and DLL imports");
    const DWORD exe = GetCurrentProcessId(), dll = fixture.pid();
    Check(rewrite.Restore(), "EXE and DLL restore");
    Check(exe == 1234 && dll == 1234 && GetCurrentProcessId() == actual && fixture.pid() == actual,
        "executable import call results");
}
struct ProtectionFault {
    inline static ProtectionFault* active = nullptr;
    decltype(&VirtualProtect) original = nullptr;
    void* target = nullptr;
    std::atomic<void**> watched{nullptr};
    std::atomic<DWORD> rejectedProtection{0};
    std::atomic<int> remaining{0};
    std::atomic<unsigned> rejected{0};
    std::atomic<bool> installForeign{false};
    static BOOL WINAPI Call(LPVOID address, SIZE_T bytes, DWORD protection, PDWORD previous) {
        auto& fault = *active;
        auto left = fault.remaining.load();
        if (address == fault.watched.load() && bytes == sizeof(void*) &&
            protection == fault.rejectedProtection.load() && left != 0) {
            while (left > 0 && !fault.remaining.compare_exchange_weak(left, left - 1)) {}
            if (!left) return fault.original(address, bytes, protection, previous);
            ++fault.rejected;
            if (fault.installForeign) InterlockedExchangePointer(fault.watched.load(), Pointer(LaterReplacement));
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        return fault.original(address, bytes, protection, previous);
    }
    ProtectionFault() {
        // Inline injection reaches the engine's cached export addresses too.
        // Only one explicitly selected IAT slot is ever made to fail.
        Check(MH_Initialize() == MH_OK, "initialize protection failure injection");
        target = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "VirtualProtect"));
        void* trampoline = nullptr;
        Check(MH_CreateHook(target, reinterpret_cast<void*>(Call), &trampoline) == MH_OK, "create protection failure injection");
        original = reinterpret_cast<decltype(original)>(trampoline);
        active = this;
        Check(MH_EnableHook(target) == MH_OK, "enable protection failure injection");
    }
    void Arm(void** slot, DWORD protection, int count, bool foreign = false) {
        watched = slot; rejectedProtection = protection; remaining = count;
        rejected = 0; installForeign = foreign;
    }
    void Close() {
        remaining = 0;
        Check(MH_DisableHook(target) == MH_OK, "disable protection failure injection");
        // A different thread may already be inside this process-wide test
        // detour. Keep its trampoline and state mapped until process exit;
        // disabling prevents new entries but is not a quiescence proof.
        target = nullptr;
    }
    ~ProtectionFault() = delete;
};
void ProtectionFailures(Fixture& first, Fixture& second) {
    void** firstSlot = first.Slot();
    const DWORD originalProtection = Protection(firstSlot);
    auto& fault = *new ProtectionFault;
    {
        LegacyImportRewrite batch({first.module, second.module}, dependency, "NamedValue", Pointer(Replacement));
        fault.Arm(second.Slot(), PAGE_READWRITE, 1);
        Check(!batch.Install() && fault.rejected == 1, "later-module protection failure was not detected");
        Check(first.named(1) == 11 && second.named(1) == 11 && batch.Restore(), "later-module failure left earlier module hooked");
    }
    {
        LegacyImportRewrite batch({first.module}, dependency, "NamedValue", Pointer(Replacement));
        fault.Arm(firstSlot, originalProtection, 1);
        Check(!batch.Install() && fault.rejected == 1, "post-store protection failure was not detected");
        Check(first.named(1) == 11 && Protection(firstSlot) == originalProtection && batch.Restore(),
            "post-store rollback failed to restore pointer and protection");
    }
    {
        LegacyImportRewrite batch({first.module}, dependency, "NamedValue", Pointer(Replacement));
        fault.Arm(firstSlot, originalProtection, -1);
        Check(!batch.Install() && fault.rejected > 0, "persistent protection failure was not detected");
        Check(first.named(1) == 101 && !batch.Restore(), "failed rollback forgot its published replacement");
        Check(Protection(firstSlot) == PAGE_READWRITE, "persistent failure fixture did not leave a pending page restoration");
        fault.remaining = 0;
        Check(batch.Restore() && first.named(1) == 11 && Protection(firstSlot) == originalProtection,
            "pending pointer/protection restoration could not be retried");
        Check(batch.Install() && batch.Restore(), "recovered plan cannot be reused");
    }
    {
        LegacyImportRewrite batch({first.module}, dependency, "NamedValue", Pointer(Replacement));
        fault.Arm(firstSlot, originalProtection, 1, true);
        Check(!batch.Install() && fault.rejected == 1 && first.named(1) == 201, "conflicting rollback replaced the foreign pointer");
        Check(!batch.Restore() && first.named(1) == 201 && Protection(firstSlot) == originalProtection,
            "foreign pointer or page restoration lost after failed install");
        DWORD previous = 0, ignored = 0;
        Check(VirtualProtect(firstSlot, sizeof(void*), PAGE_READWRITE, &previous) != 0, "remove foreign test hook protection");
        InterlockedExchangePointer(firstSlot, Pointer(Replacement));
        Check(VirtualProtect(firstSlot, sizeof(void*), previous, &ignored) != 0, "restore foreign test hook protection");
        Check(batch.Restore() && first.named(1) == 11, "conflicting rollback retry failed");
    }
    fault.Close();
}
void Lifetime(const wchar_t* path) {
    auto fixture = std::make_unique<Fixture>(path);
    const auto module = fixture->module;
    const auto invoke = fixture->named;
    auto rewrite = std::make_unique<LegacyImportRewrite>(std::vector<HMODULE>{module}, dependency, "NamedValue", Pointer(Replacement));
    fixture.reset();
    Check(rewrite->Install() && invoke(1) == 101 && rewrite->Restore() && invoke(1) == 11, "importer reference not retained");
    rewrite.reset();
    HMODULE stillLoaded = nullptr;
    Check(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(module), &stillLoaded), "successful teardown leaked importer reference");
}
void ReplacementLifetime(const wchar_t* firstPath, const wchar_t* secondPath) {
    auto first = std::make_unique<Fixture>(firstPath), second = std::make_unique<Fixture>(secondPath);
    const auto importer = first->module, replacementModule = second->module;
    const auto invoke = first->named;
    auto* hook = reinterpret_cast<void*>(GetProcAddress(second->module, "FixtureReplacement"));
    Check(hook != nullptr, "replacement export missing");
    auto rewrite = std::make_unique<LegacyImportRewrite>(std::vector<HMODULE>{importer}, dependency, "NamedValue", hook);
    first.reset(); second.reset();
    Check(rewrite->Install() && invoke(1) == 901, "replacement module was not retained");
    Check(rewrite->Restore() && invoke(1) == 11, "replacement module restoration");
    rewrite.reset();
    HMODULE stillLoaded = nullptr;
    for (auto module : {importer, replacementModule})
        Check(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(module), &stillLoaded), "successful teardown leaked a retained module");
}
void AbandonedConflict(const wchar_t* firstPath, const wchar_t* secondPath) {
    auto first = std::make_unique<Fixture>(firstPath), second = std::make_unique<Fixture>(secondPath);
    const auto importer = first->module;
    const auto invoke = first->named;
    auto* hook = reinterpret_cast<void*>(GetProcAddress(second->module, "FixtureReplacement"));
    auto lower = std::make_unique<LegacyImportRewrite>(std::vector<HMODULE>{importer}, dependency, "NamedValue", hook);
    Check(lower->Install(), "retention lower install");
    auto upper = std::make_unique<LegacyImportRewrite>(std::vector<HMODULE>{importer}, dependency, "NamedValue", Pointer(Replacement));
    Check(upper->Install(), "retention upper install");
    lower.reset(); // Its slot was replaced; cannot release restoration records or code.
    Check(invoke(1) == 101, "failed destructor restore changed the later hook");
    Check(upper->Restore() && invoke(1) == 901, "later hook lost retained predecessor");
    upper.reset();
    first.reset(); second.reset();
    Check(invoke(1) == 901, "conflicted destructor released importer or replacement code");
    // This case deliberately retains a record until process exit. Keep it last.
}
}
int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 3, "two importer paths required");
        {
            Fixture first(argv[1]), second(argv[2]);
            Basic(first, second);
            Chains(first, second);
            Invalid(first);
            Concurrent(first);
            Unreadable(first);
            Executable(first);
            ProtectionFailures(first, second);
        }
        Lifetime(argv[1]);
        ReplacementLifetime(argv[1], argv[2]);
        AbandonedConflict(argv[1], argv[2]);
        std::cout << "PASS " << checks << " import rewrite checks; 1000 concurrent install/restore cycles\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
}
