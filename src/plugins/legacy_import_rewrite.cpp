#include "legacy_import_rewrite.hpp"
#include "legacy_import_route.hpp"
#include <Psapi.h>
#include <TlHelp32.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <map>
#include <stdexcept>
#include <string>

namespace mikumikustudio::plugins {
namespace {
void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct SystemApi {
    decltype(&VirtualQuery) query;
    decltype(&VirtualProtect) protect;
    decltype(&GetModuleHandleExW) acquireModule;
    decltype(&FreeLibrary) releaseModule;
    decltype(&GetModuleInformation) moduleInformation;
    decltype(&GetCurrentProcess) process;
    decltype(&GetCurrentProcessId) processId;
    decltype(&CreateToolhelp32Snapshot) snapshot;
    decltype(&Module32FirstW) moduleFirst;
    decltype(&Module32NextW) moduleNext;
    decltype(&CloseHandle) close;
    decltype(&GetLastError) lastError;
    decltype(&lstrcmpiA) compareModule;

    template<class T> static T Resolve(HMODULE kernel, const char* name) {
        const auto result = reinterpret_cast<T>(GetProcAddress(kernel, name));
        Require(result != nullptr, "legacy import: system export unavailable");
        return result;
    }
    SystemApi() {
        const auto kernel = GetModuleHandleW(L"kernel32.dll");
        Require(kernel != nullptr, "legacy import: system module unavailable");
        query = Resolve<decltype(query)>(kernel, "VirtualQuery");
        protect = Resolve<decltype(protect)>(kernel, "VirtualProtect");
        acquireModule = Resolve<decltype(acquireModule)>(kernel, "GetModuleHandleExW");
        releaseModule = Resolve<decltype(releaseModule)>(kernel, "FreeLibrary");
        moduleInformation = Resolve<decltype(moduleInformation)>(kernel, "K32GetModuleInformation");
        process = Resolve<decltype(process)>(kernel, "GetCurrentProcess");
        processId = Resolve<decltype(processId)>(kernel, "GetCurrentProcessId");
        snapshot = Resolve<decltype(snapshot)>(kernel, "CreateToolhelp32Snapshot");
        moduleFirst = Resolve<decltype(moduleFirst)>(kernel, "Module32FirstW");
        moduleNext = Resolve<decltype(moduleNext)>(kernel, "Module32NextW");
        close = Resolve<decltype(close)>(kernel, "CloseHandle");
        lastError = Resolve<decltype(lastError)>(kernel, "GetLastError");
        compareModule = Resolve<decltype(compareModule)>(kernel, "lstrcmpiA");
    }
};
const SystemApi& NativeApi() {
    // Initialized before the first IAT publication. Direct system export
    // addresses remain independent of the imports this engine rewrites.
    // This does not bypass inline detours or hooks inside the CRT/system DLLs.
    static const SystemApi api;
    return api;
}
bool Readable(const void* address, size_t bytes) noexcept {
    auto cursor = reinterpret_cast<uintptr_t>(address);
    if (bytes > UINTPTR_MAX - cursor) return false;
    const auto end = cursor + bytes;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!NativeApi().query(reinterpret_cast<void*>(cursor), &info, sizeof(info)) ||
            info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const auto next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        if (next <= cursor) return false;
        cursor = (std::min)(end, next);
    }
    return true;
}
struct Image {
    unsigned char* base;
    size_t size;
    template<class T> T* At(size_t offset, size_t count = 1) const {
        Require(offset <= size && count <= (size - offset) / sizeof(T), "legacy import: image bounds");
        Require(Readable(base + offset, count * sizeof(T)), "legacy import: unreadable image");
        return reinterpret_cast<T*>(base + offset);
    }
    bool Name(size_t offset, const char* value, bool insensitive = false) const {
        if (insensitive) {
            std::string name;
            for (size_t i = 0; i < 32768; ++i) {
                const char ch = *At<char>(offset + i);
                if (!ch) return NativeApi().compareModule(name.c_str(), value) == 0;
                name += ch;
            }
            throw std::runtime_error("legacy import: module name too long");
        }
        for (size_t i = 0;; ++i) {
            const auto left = static_cast<unsigned char>(*At<char>(offset + i));
            const auto right = static_cast<unsigned char>(value[i]);
            if (left != right) return false;
            if (!right) return true;
        }
    }
};
void* ReadSlot(void** slot) noexcept {
    // Aligned pointer loads are atomic on AMD64. A read must not require making
    // a read-only import page writable, as a compare-exchange would.
    if (!Readable(slot, sizeof(void*))) return nullptr;
    __try { return *reinterpret_cast<void* volatile*>(slot); }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return nullptr; }
}
// Serialize our page-protection changes; third-party writers are detected by
// compare-exchange. This lock never covers releasing module references.
std::mutex& RewriteMutex() { static auto* value = new std::mutex; return *value; }
struct ModuleLease {
    HMODULE handle = nullptr;
    ~ModuleLease() { if (handle) NativeApi().releaseModule(handle); }
};
}

struct LegacyImportRoute::State {
    void** physical;
    void* adapter;
    void* original;
    alignas(void*) void* target;
    bool retired = false; // Protected by RewriteMutex, as is the registry.
    std::shared_ptr<void> adapterOwner;
};
namespace {
std::map<void**, std::weak_ptr<LegacyImportRoute::State>>& Routes() {
    static auto* routes = new std::map<void**, std::weak_ptr<LegacyImportRoute::State>>;
    return *routes;
}
std::shared_ptr<LegacyImportRoute::State> FindRoute(void** slot) {
    const auto found = Routes().find(slot);
    return found == Routes().end() ? nullptr : found->second.lock();
}
}
LegacyImportRoute::LegacyImportRoute(void** slot, void* adapter, void* original, std::shared_ptr<void> adapterOwner)
    : state_(std::make_shared<State>(State{slot, adapter, original, original})) {
    state_->adapterOwner = std::move(adapterOwner);
    std::lock_guard<std::mutex> lock(RewriteMutex());
    Require(slot && adapter && original && ReadSlot(slot) == adapter && !FindRoute(slot),
        "legacy import: invalid or duplicate adapter route");
    Routes()[slot] = state_;
}
LegacyImportRoute::~LegacyImportRoute() {
    std::lock_guard<std::mutex> lock(RewriteMutex());
    state_->retired = true;
    if (FindRoute(state_->physical) == state_) Routes().erase(state_->physical);
}
void* LegacyImportRoute::Target() const noexcept {
    return *reinterpret_cast<void* volatile*>(&state_->target);
}
bool LegacyImportRoute::Retire() noexcept {
    std::lock_guard<std::mutex> lock(RewriteMutex());
    state_->retired = true;
    return state_->target == state_->original;
}

struct LegacyImportRewrite::State {
    struct Slot {
        void** address;
        void* original;
        bool installed = false;
        bool protectionPending = false;
        DWORD protection = 0;
        std::shared_ptr<LegacyImportRoute::State> route;
    };
    std::vector<HMODULE> modules;
    std::vector<Slot> slots;
    void* replacement;
    bool installed = false;
    explicit State(void* value) : replacement(value) {}
    ~State() { for (auto it = modules.rbegin(); it != modules.rend(); ++it) NativeApi().releaseModule(*it); }

    HMODULE Retain(const void* address) {
        HMODULE module = nullptr;
        Require(address && NativeApi().acquireModule(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(address), &module), "legacy import: address is not in a loaded module");
        try { modules.push_back(module); }
        catch (...) { NativeApi().releaseModule(module); throw; }
        return module;
    }
    bool ProtectBack(Slot& slot) noexcept {
        if (!slot.protectionPending) return true;
        DWORD ignored = 0;
        if (!NativeApi().protect(slot.address, sizeof(void*), slot.protection, &ignored)) return false;
        slot.protectionPending = false;
        return true;
    }
    bool Exchange(Slot& slot, void* expected, void* desired) noexcept {
        if (slot.route) {
            const bool exchanged = InterlockedCompareExchangePointer(slot.address, desired, expected) == expected;
            if (exchanged) slot.installed = desired == replacement;
            return exchanged;
        }
        if (!ProtectBack(slot)) return false;
        MEMORY_BASIC_INFORMATION info{};
        if (!NativeApi().query(slot.address, &info, sizeof(info))) return false;
        const DWORD access = info.Protect & 0xff;
        const bool executable = access == PAGE_EXECUTE || access == PAGE_EXECUTE_READ ||
            access == PAGE_EXECUTE_READWRITE || access == PAGE_EXECUTE_WRITECOPY;
        if (!NativeApi().protect(slot.address, sizeof(void*), executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE,
                            &slot.protection)) return false;
        slot.protectionPending = true;
        const bool exchanged = InterlockedCompareExchangePointer(slot.address, desired, expected) == expected;
        if (exchanged) slot.installed = desired == replacement;
        const bool protectedAgain = ProtectBack(slot);
        return exchanged && protectedAgain;
    }
    bool Restore() noexcept {
        bool complete = true;
        for (auto it = slots.rbegin(); it != slots.rend(); ++it) {
            auto& slot = *it;
            if (slot.installed) {
                const auto current = ReadSlot(slot.address);
                if (current == slot.original) slot.installed = false;
                else if (current != replacement || !Exchange(slot, replacement, slot.original)) complete = false;
            }
            if (!ProtectBack(slot)) complete = false;
        }
        if (complete) installed = false;
        return complete;
    }
};

LegacyImportRewrite::LegacyImportRewrite(const std::vector<HMODULE>& images, const char* module,
        const char* function, void* replacement, int ordinal) : state_(std::make_unique<State>(replacement)) {
    Require(module && *module && replacement && ordinal >= -1 && ordinal <= 65535 &&
        ((function && *function) || ordinal >= 0), "legacy import: invalid rewrite request");
    state_->Retain(replacement);
    std::vector<HMODULE> visited;
    for (const auto handle : images) {
        if (std::find(visited.begin(), visited.end(), handle) != visited.end()) continue;
        ModuleLease imageLease;
        Require(handle && NativeApi().acquireModule(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(handle), &imageLease.handle) && imageLease.handle == handle,
            "legacy import: expected module base");
        visited.push_back(handle);
        MODULEINFO info{};
        Require(NativeApi().moduleInformation(NativeApi().process(), handle, &info, sizeof(info)) != 0,
            "legacy import: module information unavailable");
        const Image image{static_cast<unsigned char*>(info.lpBaseOfDll), info.SizeOfImage};
        const auto* dos = image.At<IMAGE_DOS_HEADER>(0);
        Require(dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew >= 0, "legacy import: DOS header");
        const auto* nt = image.At<IMAGE_NT_HEADERS64>(dos->e_lfanew);
        Require(nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
            nt->FileHeader.SizeOfOptionalHeader >= sizeof(IMAGE_OPTIONAL_HEADER64) &&
            nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC, "legacy import: AMD64 image required");
        if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT) continue;
        const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!directory.VirtualAddress && !directory.Size) continue;
        Require(directory.VirtualAddress && directory.Size >= sizeof(IMAGE_IMPORT_DESCRIPTOR), "legacy import: directory");
        const auto count = directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
        const auto* imports = image.At<IMAGE_IMPORT_DESCRIPTOR>(directory.VirtualAddress, count);
        bool finished = false;
        for (size_t d = 0; d < count; ++d) {
            const auto& desc = imports[d];
            if (!desc.Name) { finished = true; break; }
            if (!image.Name(desc.Name, module, true)) continue;
            Require(desc.OriginalFirstThunk && desc.FirstThunk, "legacy import: missing lookup table");
            for (size_t i = 0;; ++i) {
                const auto lookup = image.At<IMAGE_THUNK_DATA64>(size_t(desc.OriginalFirstThunk) + i * 8)->u1.AddressOfData;
                auto** slot = image.At<void*>(size_t(desc.FirstThunk) + i * 8);
                Require(reinterpret_cast<uintptr_t>(slot) % alignof(void*) == 0, "legacy import: unaligned slot");
                if (!lookup || !ReadSlot(slot)) break;
                const bool byOrdinal = IMAGE_SNAP_BY_ORDINAL64(lookup);
                const bool match = byOrdinal ? ordinal >= 0 && IMAGE_ORDINAL64(lookup) == unsigned(ordinal) :
                    function && image.Name(size_t(lookup) + offsetof(IMAGE_IMPORT_BY_NAME, Name), function);
                if (!match) continue;
                std::shared_ptr<LegacyImportRoute::State> route;
                {
                    std::lock_guard<std::mutex> lock(RewriteMutex());
                    route = FindRoute(slot);
                    Require(!route || (!route->retired && ReadSlot(slot) == route->adapter),
                        "legacy import: adapter route retired or displaced");
                }
                if (route) slot = &route->target;
                auto* original = ReadSlot(slot);
                state_->Retain(original);
                if (route && !route->adapterOwner) state_->Retain(route->adapter);
                state_->modules.push_back(imageLease.handle);
                imageLease.handle = nullptr;
                state_->slots.push_back({slot, original});
                state_->slots.back().route = std::move(route);
                break; // Upstream changes only the first matching thunk per image.
            }
            finished = true;
            break; // Upstream searches the first matching import descriptor.
        }
        Require(finished, "legacy import: unterminated directory");
    }
}
std::unique_ptr<LegacyImportRewrite> LegacyImportRewrite::PrepareProcess(const char* module,
        const char* function, void* replacement, int ordinal) {
    struct Snapshot {
        HANDLE handle = INVALID_HANDLE_VALUE;
        ~Snapshot() { if (handle != INVALID_HANDLE_VALUE) NativeApi().close(handle); }
    } snapshot;
    // The loader may be changing its module list while Toolhelp snapshots it.
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        snapshot.handle = NativeApi().snapshot(TH32CS_SNAPMODULE, NativeApi().processId());
        if (snapshot.handle != INVALID_HANDLE_VALUE || NativeApi().lastError() != ERROR_BAD_LENGTH) break;
    }
    Require(snapshot.handle != INVALID_HANDLE_VALUE, "legacy import: module snapshot failed");
    std::vector<std::unique_ptr<ModuleLease>> leases;
    std::vector<HMODULE> images;
    MODULEENTRY32W entry{}; entry.dwSize = sizeof(entry);
    BOOL found = NativeApi().moduleFirst(snapshot.handle, &entry);
    DWORD enumerationError = found ? ERROR_SUCCESS : NativeApi().lastError();
    while (found) {
        Require(images.size() < 65536, "legacy import: module enumeration limit");
        auto lease = std::make_unique<ModuleLease>();
        if (NativeApi().acquireModule(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(entry.modBaseAddr), &lease->handle)) {
            // A module can disappear between snapshot and acquisition. Keep
            // only a currently loaded image at the enumerated base address.
            if (lease->handle == entry.hModule) {
                images.push_back(lease->handle);
                leases.push_back(std::move(lease));
            }
        } else Require(NativeApi().lastError() == ERROR_MOD_NOT_FOUND, "legacy import: module acquisition failed");
        found = NativeApi().moduleNext(snapshot.handle, &entry);
        enumerationError = found ? ERROR_SUCCESS : NativeApi().lastError();
    }
    Require(enumerationError == ERROR_NO_MORE_FILES, "legacy import: module enumeration failed");
    return std::make_unique<LegacyImportRewrite>(images, module, function, replacement, ordinal);
}
LegacyImportRewrite::~LegacyImportRewrite() {
    if (!Restore()) (void)state_.release(); // Keep pins and restoration records after a foreign conflict.
}
size_t LegacyImportRewrite::SlotCount() const noexcept { return state_->slots.size(); }
void* LegacyImportRewrite::Original() const noexcept {
    return state_->slots.empty() ? nullptr : state_->slots.back().original;
}
bool LegacyImportRewrite::Install() noexcept {
    std::lock_guard<std::mutex> lock(RewriteMutex());
    if (state_->installed) return false;
    for (const auto& slot : state_->slots) {
        if (slot.installed || slot.protectionPending || ReadSlot(slot.address) != slot.original) return false;
        if (slot.route) {
            if (slot.route->retired || ReadSlot(slot.route->physical) != slot.route->adapter ||
                FindRoute(slot.route->physical) != slot.route) return false;
        } else if (FindRoute(slot.address)) return false; // Adapter appeared after preparation.
    }
    for (auto& slot : state_->slots) {
        if (!state_->Exchange(slot, slot.original, state_->replacement)) {
            state_->Restore();
            return false;
        }
    }
    state_->installed = !state_->slots.empty();
    return state_->installed;
}
bool LegacyImportRewrite::Restore() noexcept {
    std::lock_guard<std::mutex> lock(RewriteMutex());
    return state_->Restore();
}
}
