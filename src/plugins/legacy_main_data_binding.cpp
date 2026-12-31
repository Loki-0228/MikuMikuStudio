#include "legacy_main_data_binding.hpp"
#include "legacy_import_route.hpp"
#include "legacy_module_redirect.hpp"
#include <Psapi.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace mikumikustudio::plugins {
namespace {
constexpr size_t rootRva = 0x1445F8;
constexpr size_t versionRva = 0x132EA8;
void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
using ModuleFunction = HMODULE(WINAPI*)(LPCWSTR);
using ModuleFunctionA = HMODULE(WINAPI*)(LPCSTR);
ModuleFunction NativeModuleHandle() {
    // Resolve before installing the adapter. Its ordinary fallback must not
    // recurse through a process-wide hook of this host's own IAT.
    static const auto value = reinterpret_cast<ModuleFunction>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetModuleHandleW"));
    Require(value != nullptr, "legacy getter: system module query unavailable");
    return value;
}
ModuleFunctionA NativeModuleHandleA() {
    static const auto value = reinterpret_cast<ModuleFunctionA>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetModuleHandleA"));
    Require(value != nullptr, "legacy getter: system ANSI module query unavailable");
    return value;
}
std::shared_ptr<void> ModuleEntry(void* context, void* dispatch) {
    // AMD64 leaf tail stub: RCX retains the WinAPI argument, RDX identifies
    // this import, and R8 captures the original return address. No stack or
    // nonvolatile register changes, synthetic return addresses or unwind frame.
    unsigned char code[] = {
        0xf3, 0x0f, 0x1e, 0xfa,             // ENDBR64 (NOP on older CPUs)
        0x48, 0xba, 0,0,0,0,0,0,0,0,       // mov rdx, context
        0x4c, 0x8b, 0x04, 0x24,             // mov r8, [rsp]
        0x48, 0xb8, 0,0,0,0,0,0,0,0,       // mov rax, dispatch
        0xff, 0xe0                          // jmp rax
    };
    std::memcpy(code + 6, &context, sizeof(context));
    std::memcpy(code + 20, &dispatch, sizeof(dispatch));
    auto memory = std::shared_ptr<void>(VirtualAlloc(nullptr, sizeof(code), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE),
        [](void* value) { if (value) VirtualFree(value, 0, MEM_RELEASE); });
    Require(bool(memory), "legacy getter: cannot allocate import entry");
    std::memcpy(memory.get(), code, sizeof(code));
    DWORD previous = 0;
    Require(VirtualProtect(memory.get(), sizeof(code), PAGE_EXECUTE_READ, &previous) != FALSE &&
        FlushInstructionCache(GetCurrentProcess(), memory.get(), sizeof(code)) != FALSE,
        "legacy getter: cannot publish executable import entry");
    return memory;
}

bool Readable(const void* memory, size_t bytes) noexcept {
    auto cursor = reinterpret_cast<uintptr_t>(memory);
    if (bytes > UINTPTR_MAX - cursor) return false;
    const auto end = cursor + bytes;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<void*>(cursor), &info, sizeof(info)) ||
            info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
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
        Require(offset <= size && count <= (size - offset) / sizeof(T), "legacy getter: image range");
        Require(Readable(base + offset, count * sizeof(T)), "legacy getter: unreadable image range");
        return reinterpret_cast<T*>(base + offset);
    }
    bool Name(size_t offset, const char* expected) const {
        const auto count = std::strlen(expected) + 1;
        for (size_t i = 0; i < count; ++i)
            if (*At<char>(offset + i) != expected[i]) return false;
        return true;
    }
};

struct AnchorRegistry {
    std::mutex mutex;
    std::map<uintptr_t, LegacyAnchorInfo> entries;
    std::map<uintptr_t, double> moduleVersions;
    double lastVersion = 9.32;
    static AnchorRegistry& Instance() noexcept {
        static auto* inst = new AnchorRegistry();
        return *inst;
    }
    void RegisterModule(HMODULE module, LegacyMmdVersion version) noexcept {
        if (!module) return;
        const double ver = LegacyMmdLayout{version}.VersionDouble();
        try {
            std::lock_guard<std::mutex> lock(mutex);
            moduleVersions[reinterpret_cast<uintptr_t>(module)] = ver;
            lastVersion = ver;
        } catch (...) {}
    }
    void UnregisterModule(HMODULE module) noexcept {
        if (!module) return;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            moduleVersions.erase(reinterpret_cast<uintptr_t>(module));
        } catch (...) {}
    }
    double VersionForCaller(LPCVOID callerAddress) noexcept {
        if (callerAddress) {
            HMODULE caller = nullptr;
            if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     reinterpret_cast<LPCWSTR>(callerAddress), &caller) &&
                caller) {
                try {
                    std::lock_guard<std::mutex> lock(mutex);
                    const auto it = moduleVersions.find(reinterpret_cast<uintptr_t>(caller));
                    if (it != moduleVersions.end()) return it->second;
                } catch (...) {}
            }
        }
        return ActiveVersion();
    }
    void Add(void* base, size_t sizeOfImage, size_t entryRva, double version) noexcept {
        if (!base) return;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            entries[reinterpret_cast<uintptr_t>(base)] = {
                static_cast<HMODULE>(base), sizeOfImage, entryRva, version
            };
            lastVersion = version;
        } catch (...) {}
    }
    double ActiveVersion() noexcept {
        try {
            std::lock_guard<std::mutex> lock(mutex);
            if (!entries.empty()) return entries.rbegin()->second.version;
            return lastVersion;
        } catch (...) { return 9.32; }
    }
    void Remove(void* base) noexcept {
        if (!base) return;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            entries.erase(reinterpret_cast<uintptr_t>(base));
        } catch (...) {}
    }
    bool FindExact(HMODULE module, LegacyAnchorInfo& out) noexcept {
        if (!module) return false;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            const auto it = entries.find(reinterpret_cast<uintptr_t>(module));
            if (it == entries.end()) return false;
            out = it->second;
            return true;
        } catch (...) { return false; }
    }
    bool FindByAddress(LPCVOID address, LegacyAnchorInfo& out) noexcept {
        if (!address) return false;
        const auto addr = reinterpret_cast<uintptr_t>(address);
        try {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = entries.upper_bound(addr);
            if (it == entries.begin()) return false;
            --it;
            const auto baseAddr = it->first;
            const auto span = rootRva + sizeof(void*);
            if (addr >= baseAddr && addr - baseAddr < span) {
                out = it->second;
                return true;
            }
            return false;
        } catch (...) { return false; }
    }
};

struct Anchor {
    void* base = nullptr;
    explicit Anchor(double mmdVersion = 9.32) {
        const bool is926 = mmdVersion < 9.30;
        const size_t sizeOfImage = is926 ? 0x1A9000u : 0x1A8000u;
        const size_t entryRva = 0x1000u;
        base = VirtualAlloc(nullptr, rootRva + sizeof(void*), MEM_RESERVE, PAGE_NOACCESS);
        Require(base != nullptr, "legacy getter: cannot reserve anchor");
        SYSTEM_INFO info{}; GetSystemInfo(&info);
        auto* rootPage = static_cast<unsigned char*>(base) + rootRva / info.dwPageSize * info.dwPageSize;
        if (!VirtualAlloc(rootPage, info.dwPageSize, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
            throw std::runtime_error("legacy getter: cannot commit anchor");
        }
        auto* verPage = static_cast<unsigned char*>(base) + versionRva / info.dwPageSize * info.dwPageSize;
        if (verPage != rootPage && !VirtualAlloc(verPage, info.dwPageSize, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
            throw std::runtime_error("legacy getter: cannot commit version anchor");
        }
        std::memcpy(static_cast<unsigned char*>(base) + versionRva, &mmdVersion, sizeof(mmdVersion));
        DWORD ignored = 0;
        if (verPage != rootPage && !VirtualProtect(verPage, info.dwPageSize, PAGE_READONLY, &ignored)) {
            VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
            throw std::runtime_error("legacy getter: cannot protect version anchor");
        }
        // Populate an isolated PE64 header at base matching the selected legacy
        // directory layout version (9.26 or 9.32) so version checks succeed
        // without exposing or aliasing real MMS host memory.
        auto* headerPage = static_cast<unsigned char*>(base);
        if (headerPage != rootPage && headerPage != verPage &&
            !VirtualAlloc(headerPage, info.dwPageSize, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
            throw std::runtime_error("legacy getter: cannot commit header anchor");
        }
        if (headerPage != rootPage && headerPage != verPage) {
            IMAGE_DOS_HEADER dos{};
            dos.e_magic = IMAGE_DOS_SIGNATURE;
            dos.e_lfanew = 0x80;
            IMAGE_NT_HEADERS64 nt{};
            nt.Signature = IMAGE_NT_SIGNATURE;
            nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
            nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
            nt.FileHeader.TimeDateStamp = is926 ? 0x549168F1u : 0x5DEC0538u;
            nt.FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE;
            nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
            nt.OptionalHeader.ImageBase = reinterpret_cast<ULONGLONG>(base);
            nt.OptionalHeader.AddressOfEntryPoint = static_cast<DWORD>(entryRva);
            nt.OptionalHeader.SectionAlignment = 0x1000u;
            nt.OptionalHeader.FileAlignment = 0x200u;
            nt.OptionalHeader.MajorOperatingSystemVersion = 5;
            nt.OptionalHeader.MinorOperatingSystemVersion = 2;
            nt.OptionalHeader.MajorSubsystemVersion = 5;
            nt.OptionalHeader.MinorSubsystemVersion = 2;
            nt.OptionalHeader.SizeOfImage = static_cast<DWORD>(sizeOfImage);
            nt.OptionalHeader.SizeOfHeaders = 0x400u;
            nt.OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_GUI;
            nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
            std::memcpy(headerPage, &dos, sizeof(dos));
            std::memcpy(headerPage + dos.e_lfanew, &nt, sizeof(nt));
            if (!VirtualProtect(headerPage, info.dwPageSize, PAGE_READONLY, &ignored)) {
                VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
                throw std::runtime_error("legacy getter: cannot protect header anchor");
            }
        }
        // MMD 9.26 layout probe (read-only): some legacy wrappers verify that
        // the two ExpGetPmdNum/ExpGetPmdBoneNum entry RVAs still load the
        // global MMDMainData* slot at RVA 0x1445F8. Only commit this single
        // PAGE_READONLY data page when running the 9.26 layout.
        if (is926) {
            constexpr size_t expPmdNumRva = 0xDB5C0u;
            constexpr size_t expPmdBoneNumRva = 0xDB690u;
            static constexpr unsigned char expPmdNumSig[7] = {0x48, 0x8B, 0x05, 0x31, 0x90, 0x06, 0x00};
            static constexpr unsigned char expPmdBoneNumSig[7] = {0x4C, 0x8B, 0x15, 0x61, 0x8F, 0x06, 0x00};
            auto* sigPage = static_cast<unsigned char*>(base) + (expPmdNumRva / info.dwPageSize) * info.dwPageSize;
            const size_t sigPageOffset = static_cast<size_t>(sigPage - static_cast<unsigned char*>(base));
            if (sigPage != rootPage && sigPage != verPage && sigPage != headerPage &&
                expPmdBoneNumRva + sizeof(expPmdBoneNumSig) <= sigPageOffset + info.dwPageSize) {
                if (!VirtualAlloc(sigPage, info.dwPageSize, MEM_COMMIT, PAGE_READWRITE)) {
                    VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
                    throw std::runtime_error("legacy getter: cannot commit signature anchor");
                }
                std::memcpy(static_cast<unsigned char*>(base) + expPmdNumRva, expPmdNumSig, sizeof(expPmdNumSig));
                std::memcpy(static_cast<unsigned char*>(base) + expPmdBoneNumRva, expPmdBoneNumSig, sizeof(expPmdBoneNumSig));
                if (!VirtualProtect(sigPage, info.dwPageSize, PAGE_READONLY, &ignored)) {
                    VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
                    throw std::runtime_error("legacy getter: cannot protect signature anchor");
                }
            }
        }
        AnchorRegistry::Instance().Add(base, sizeOfImage, entryRva, mmdVersion);
    }
    ~Anchor() {
        if (base) {
            AnchorRegistry::Instance().Remove(base);
            VirtualFree(base, 0, MEM_RELEASE);
        }
    }
    void** Slot() const { return reinterpret_cast<void**>(static_cast<unsigned char*>(base) + rootRva); }
    void Set(void* root) {
        DWORD previous = 0;
        Require(VirtualProtect(Slot(), sizeof(void*), PAGE_READWRITE, &previous) != 0,
                "legacy getter: cannot publish anchor");
        InterlockedExchangePointer(Slot(), root);
        DWORD ignored = 0;
        if (!VirtualProtect(Slot(), sizeof(void*), PAGE_READONLY, &ignored)) {
            // Set may fail after the pointer store. Do not leave a candidate
            // that the caller will discard reachable from this anchor.
            InterlockedExchangePointer(Slot(), nullptr);
            throw std::runtime_error("legacy getter: cannot protect anchor");
        }
    }
};

enum class GetterKind { None, Root, Version, Header };
enum class HostQuery { Other, Unnamed, Exe, Stem };

GetterKind ClassifyOffset(uint32_t offset) noexcept {
    if (offset == rootRva) return GetterKind::Root;
    if (offset == versionRva) return GetterKind::Version;
    return GetterKind::None;
}

// Some compilers split the DOS signature check into a WORD load and
// register comparison. Require the exact signature, the same register
// throughout, and a subsequent e_lfanew read from the saved module.
bool SplitHeaderCheck(const unsigned char* code, size_t n, unsigned bases) noexcept {
    if (n < 3 || code[0] != 0x0F || code[1] != 0xB7 || (code[2] & 0xC0)) return false;
    const unsigned base = code[2] & 7, value = code[2] >> 3;
    if (base == 4 || base == 5 || !(bases & (1u << base))) return false;
    bases &= ~(1u << value);
    code += 3; n -= 3;
    size_t cmp = 0;
    if (n >= 8 && code[0] >= 0xB8 && code[0] <= 0xBF && code[1] == 0x4D &&
        code[2] == 0x5A && !code[3] && !code[4] && code[5] == 0x66 &&
        (code[6] == 0x39 || code[6] == 0x3B)) {
        const unsigned literal = code[0] - 0xB8;
        if (literal == value || (code[7] != 0xC0 + value * 8 + literal &&
                                 code[7] != 0xC0 + literal * 8 + value)) return false;
        bases &= ~(1u << literal);
        cmp = 8;
    } else if (n >= 6 && code[0] == 0x81 && code[1] == 0xF8 + value &&
               code[2] == 0x4D && code[3] == 0x5A && !code[4] && !code[5]) cmp = 6;
    else if (n >= 5 && code[0] == 0x66 && code[1] == 0x81 && code[2] == 0xF8 + value &&
             code[3] == 0x4D && code[4] == 0x5A) cmp = 5;
    if (!cmp || n < cmp + 2) return false;
    const size_t branch = code[cmp] == 0x75 ? 2 : (code[cmp] == 0x0F && code[cmp + 1] == 0x85 ? 6 : 0);
    if (!branch || n < cmp + branch + 4) return false;
    code += cmp + branch;
    return (code[0] & 0xFA) == 0x48 && code[1] == 0x63 && (code[2] & 0xC0) == 0x40 &&
           (code[2] & 7) != 4 && (bases & (1u << ((code[2] & 7) + 8 * (code[0] & 1)))) &&
           code[3] == offsetof(IMAGE_DOS_HEADER, e_lfanew);
}

// Accept a single direct, same-section call/tail jump with the handle as
// the first argument. Only a leaf that returns an exact SDK field qualifies.
GetterKind LeafGetter(const unsigned char* code, size_t n, uintptr_t begin, uintptr_t end) noexcept {
    if (n >= 4 && code[0] == 0x48 && code[1] == 0x83 && code[2] == 0xC4 &&
        code[3] <= 0x7F && !(code[3] & 7)) {
        code += 4; n -= 4;
        if (!n || (code[0] != 0xE9 && code[0] != 0xEB)) return GetterKind::None;
    }
    if (n < 2) return GetterKind::None;
    const auto address = reinterpret_cast<uintptr_t>(code);
    uintptr_t target = 0;
    if (code[0] == 0xEB) target = address + 2 + static_cast<int8_t>(code[1]);
    else if (n >= 5 && (code[0] == 0xE8 || code[0] == 0xE9)) {
        int32_t offset;
        std::memcpy(&offset, code + 1, sizeof(offset));
        target = address + 5 + offset;
    } else return GetterKind::None;
    if (target < begin || target >= end || end - target < 8) return GetterKind::None;
    const auto* leaf = reinterpret_cast<const unsigned char*>(target);
    if (!Readable(leaf, 8)) return GetterKind::None;
    uint32_t field;
    // mov rax,[rcx+disp32]; ret
    if (leaf[0] == 0x48 && leaf[1] == 0x8B && leaf[2] == 0x81 && leaf[7] == 0xC3) {
        std::memcpy(&field, leaf + 3, sizeof(field));
        return ClassifyOffset(field);
    }
    // movsd xmm0,[rcx+disp32]; ret
    if (leaf[0] == 0xF2 && leaf[1] == 0x0F && leaf[2] == 0x10 && leaf[3] == 0x81 &&
        end - target >= 9 && Readable(leaf + 8, 1) && leaf[8] == 0xC3) {
        std::memcpy(&field, leaf + 4, sizeof(field));
        if (field == versionRva) return GetterKind::Version;
    }
    return GetterKind::None;
}

GetterKind GetterUse(const unsigned char* code, size_t available, uintptr_t begin, uintptr_t end,
                     bool mme, const char*& reason) noexcept {
    // These are x64 instructions consuming GetModuleHandleW/A's RAX return.
    // The return address is a live instruction boundary, not a byte-pattern
    // search through arbitrary executable data. Require exact SDK/EXE RVAs.
    const auto advance = [&](size_t n) { code += n; available -= n; };
    // A combined version/root getter often saves RAX before checking it.
    // Track one register copy or a matched local spill/reload.
    reason = "unrecognized-use";
    unsigned bases = 1; // RAX
    int spill = -1;
    if (available >= 3 && (code[0] == 0x48 || code[0] == 0x4C) &&
        code[1] == 0x8B && (code[2] & 0xC7) == 0xC0) {
        bases |= 1u << (((code[2] >> 3) & 7) + (code[0] == 0x4C ? 8 : 0));
        advance(3);
    } else if (available >= 3 && (code[0] == 0x48 || code[0] == 0x49) &&
               code[1] == 0x89 && (code[2] & 0xF8) == 0xC0) {
        bases |= 1u << ((code[2] & 7) + (code[0] == 0x49 ? 8 : 0));
        advance(3);
    } else if (available >= 5 && code[0] == 0x48 && code[1] == 0x89 && code[2] == 0x44 && code[3] == 0x24) {
        spill = code[4];
        advance(5);
    }
    // Follow only the non-null arm of a short, forward handle guard.
    size_t test = 0;
    if (available >= 3 && (code[0] == 0x48 || code[0] == 0x4D) && code[1] == 0x85 &&
        code[2] == 0xC0 + 9 * (code[2] & 7) &&
        (bases & (1u << ((code[2] & 7) + (code[0] == 0x4D ? 8 : 0))))) test = 3;
    else if (available >= 6 && code[0] == 0x48 && code[1] == 0x83 && code[2] == 0x7C &&
             code[3] == 0x24 && code[4] == spill && !code[5]) test = 6;
    if (test) {
        reason = "unrecognized-guard";
        advance(test);
        if (available >= 2 && code[0] == 0x74) advance(2);
        else if (available >= 2 && code[0] == 0x75 && code[1] < available - 2) advance(2 + code[1]);
        else if (available >= 6 && code[0] == 0x0F && code[1] == 0x84) advance(6);
        else return GetterKind::None;
    }
    if (spill >= 0) {
        // /Od can reload the output argument before the saved module.
        bases = 0;
        for (int i = 0; i < 2 && available >= 5 && code[0] == 0x48 && code[1] == 0x8B &&
             (code[2] & 0xC7) == 0x44 && code[3] == 0x24; ++i) {
            if (code[4] == spill) bases = 1u << ((code[2] >> 3) & 7);
            advance(5);
            if (bases) break;
        }
        if (!bases) { reason = "saved-base-not-reloaded"; return GetterKind::None; }
    }
    if (mme && (bases & 2)) {
        const auto leaf = LeafGetter(code, available, begin, end);
        if (leaf != GetterKind::None) { reason = "sdk-leaf"; return leaf; }
    }
    if (mme && SplitHeaderCheck(code, available, bases)) {
        reason = "split-mz-check";
        return GetterKind::Header;
    }
    // Some MME wrappers guard a VirtualQuery-based DOS/PE header probe with:
    //   lea reg, [base-1]; cmp reg, -0x42; ja ...; lea reg2, [base+0x40]
    if (mme && available >= 18 && code[0] == 0x48 && code[1] == 0x8D &&
        (code[2] & 0xC0) == 0x40 && code[3] == 0xFF &&
        (code[2] & 7) != 4 && (bases & (1u << (code[2] & 7)))) {
        const unsigned rangeReg = (code[2] >> 3) & 7;
        const size_t jaLen = (code[8] == 0x77) ? 2 : (code[8] == 0x0F && code[9] == 0x87 ? 6 : 0);
        if (jaLen && code[4] == 0x48 && code[5] == 0x83 && code[6] == static_cast<unsigned char>(0xF8 + rangeReg) &&
            code[7] == 0xBE && available >= 8 + jaLen + 4) {
            const auto* after = code + 8 + jaLen;
            if ((after[0] & 0xFA) == 0x48 && after[1] == 0x8D &&
                (after[2] & 0xC0) == 0x40 && (after[2] & 7) != 4 &&
                (bases & (1u << ((after[2] & 7) + 8 * (after[0] & 1)))) &&
                after[3] == sizeof(IMAGE_DOS_HEADER)) {
                reason = "guarded-dos-range";
                return GetterKind::Header;
            }
        }
    }
    reason = "direct";
    const auto atOffset = [&](uint32_t rva) {
        const auto kind = ClassifyOffset(rva);
        if (kind == GetterKind::None) reason = "unsupported-offset";
        return kind;
    };
    const auto knownBase = [&](unsigned char rex, unsigned char operand) {
        const unsigned reg = (operand & 7) + ((rex & 1) ? 8 : 0);
        return (operand & 0xC0) == 0x80 && (operand & 7) != 4 && (bases & (1u << reg));
    };
    uint32_t offset = 0;
    if (available >= 7 && (code[0] & 0xFA) == 0x48 &&
        (code[1] == 0x8D || code[1] == 0x8B) && knownBase(code[0], code[2])) {
        std::memcpy(&offset, code + 3, sizeof(offset));
        return atOffset(offset);
    }
    if (available >= 8 && (code[0] == 0x48 || code[0] == 0x49) && code[1] == 0x83 &&
        (code[2] & 0x38) == 0x38 && knownBase(code[0], code[2]) && !code[7]) {
        std::memcpy(&offset, code + 3, sizeof(offset));
        if (offset != rootRva) { reason = "unsupported-offset"; return GetterKind::None; }
        return GetterKind::Root;
    }
    if ((bases & 1) && available >= 6 && code[0] == 0x48 && code[1] == 0x05) {
        std::memcpy(&offset, code + 2, sizeof(offset));
        return atOffset(offset);
    }
    if ((bases & 1) && available >= 7 && code[0] == 0x48 && code[1] == 0x81 && code[2] == 0xC0) {
        std::memcpy(&offset, code + 3, sizeof(offset));
        return atOffset(offset);
    }
    // SSE2 scalar double load/compare directly off [base + disp32]:
    // movsd/addsd..divsd (F2 [REX] 0F op modrm disp32) or ucomisd/comisd (66 [REX] 0F 2E/2F modrm disp32).
    if (available >= 8 && (code[0] == 0xF2 || code[0] == 0x66)) {
        size_t pos = 1;
        const unsigned char rex = (code[pos] & 0xF0) == 0x40 ? code[pos++] : 0;
        if (pos + 7 <= available && code[pos] == 0x0F) {
            const unsigned char op = code[pos + 1];
            const bool validOp = (code[0] == 0xF2 && (op == 0x10 || op == 0x2C || op == 0x2D || op == 0xC2 ||
                                                      (op >= 0x58 && op <= 0x5F && op != 0x5B))) ||
                                 (code[0] == 0x66 && (op == 0x2E || op == 0x2F));
            if (validOp && knownBase(rex, code[pos + 2])) {
                std::memcpy(&offset, code + pos + 3, sizeof(offset));
                return atOffset(offset);
            }
        }
    }
    // PE DOS signature ('MZ' / 0x5A4D) check immediately after GetModuleHandleW(nullptr).
    if (available >= 5 && code[0] == 0x66 && code[1] == 0x81 &&
        (code[2] & 0xF8) == 0x38 && (code[2] & 7) != 4 && (code[2] & 7) != 5 && (bases & (1u << (code[2] & 7))) &&
        code[3] == 0x4D && code[4] == 0x5A)
        return GetterKind::Header;
    // MSVC also materializes the signature in a register. Require the
    // comparison to use that same register and leave the base in RAX.
    const bool word = available && code[0] == 0x66;
    const size_t mov = word ? 1 : 0, cmp = word ? 4 : 5;
    if ((bases & 1) && available >= cmp + 3 && code[mov] >= 0xB9 && code[mov] <= 0xBF &&
        code[mov + 1] == 0x4D && code[mov + 2] == 0x5A &&
        (word || (!code[3] && !code[4])) && code[cmp] == 0x66 &&
        (code[cmp + 1] == 0x39 || code[cmp + 1] == 0x3B) && code[cmp + 2] == (code[mov] - 0xB8) * 8)
        return GetterKind::Header;
    reason = spill >= 0 ? "unrecognized-reload" : bases != 1 ? "unrecognized-saved-base" :
             test ? "unrecognized-guarded-use" : "unrecognized-use";
    return GetterKind::None;
}
}

struct LegacyMainDataBinding::State {
    struct Context {
        std::weak_ptr<State> owner;
        size_t index;
        std::shared_ptr<void> code;
    };
    struct Import {
        void** slot;
        void* original;
        bool ansi = false;
        std::shared_ptr<Context> context;
        std::unique_ptr<LegacyImportRoute> route;
    };
    HMODULE module = nullptr;
    DWORD thread = GetCurrentThreadId();
    Image image{};
    double mmdVersion = 9.32;
    Anchor active, unavailable;
    explicit State(LegacyMmdVersion ver)
        : mmdVersion(LegacyMmdLayout{ver}.VersionDouble()),
          active(mmdVersion), unavailable(mmdVersion) {}
    std::vector<Import> imports;
    std::vector<std::pair<uintptr_t, uintptr_t>> codeRanges;
    bool retired = false;
    bool resolving = false;
    size_t forwarding = 0;
    HMODULE executable = NativeModuleHandle()(nullptr);
    bool redirectProviderName = false;
    uint64_t publication = 0;
    std::shared_ptr<const Resolver> resolver;
    std::shared_ptr<const Listener> listener;
    std::shared_ptr<void> published;
    VersionRead versionRead = VersionRead::Isolated;
    QueryLog log;
    struct Observation {
        DWORD rva, error;
        GetterKind kind;
        HostQuery request;
        HMODULE native;
        bool ansi, ready;
    };
    std::vector<Observation> logged;
    bool limitReported = false;
    HMODULE Query(HMODULE result, HostQuery request, bool ansi, const void* caller, DWORD error);
    void Report(const Observation& query, const char* reason) noexcept;
    static HMODULE AcquireAnchor(State* state);

    // The registry retains failed restorations, including their module pin.
    static std::mutex& mutex;
    static std::map<uintptr_t, std::shared_ptr<State>>& bindings;
    ~State() {
        if (module) {
            AnchorRegistry::Instance().UnregisterModule(module);
            FreeLibrary(module);
        }
    }
    GetterKind Getter(const void* address, const char*& reason) const noexcept {
        const auto value = reinterpret_cast<uintptr_t>(address);
        for (const auto& range : codeRanges) {
            if (value >= range.first && value < range.second) {
                const auto bytes = (std::min)(size_t(40), size_t(range.second - value));
                if (!Readable(address, bytes)) { reason = "unreadable-call-site"; return GetterKind::None; }
                return GetterUse(static_cast<const unsigned char*>(address), bytes, range.first, range.second,
                                 versionRead == VersionRead::WithOwnerScene, reason);
            }
        }
        reason = "outside-module-code";
        return GetterKind::None;
    }
};
// Failed teardown can leave a later foreign hook chained through this shim.
// Keep its registry and module pins through CRT destruction/DLL detach too.
std::mutex& LegacyMainDataBinding::State::mutex = *new std::mutex;
std::map<uintptr_t, std::shared_ptr<LegacyMainDataBinding::State>>& LegacyMainDataBinding::State::bindings =
    *new std::map<uintptr_t, std::shared_ptr<LegacyMainDataBinding::State>>;

struct LegacyMainDataBinding::WorkerScope::AnchorStorage {
    Anchor anchor;
    explicit AnchorStorage(double ver) : anchor(ver) {}
};
thread_local LegacyMainDataBinding::WorkerScope* LegacyMainDataBinding::WorkerScope::top_ = nullptr;
LegacyMainDataBinding::WorkerScope::WorkerScope(const std::vector<std::shared_ptr<LegacyMainDataBinding>>& bindings,
                                               std::function<void*()> resolve)
    : bindings_(bindings), resolve_(std::move(resolve)), previous_(top_) { top_ = this; }
LegacyMainDataBinding::WorkerScope::~WorkerScope() { top_ = previous_; }
HMODULE LegacyMainDataBinding::WorkerScope::Lookup(const State& state) noexcept {
    for (auto* scope = top_; scope; scope = scope->previous_) {
        const auto& bindings = scope->bindings_;
        if (std::none_of(bindings.begin(), bindings.end(), [&](const auto& b) { return b->state_.get() == &state; })) continue;
        try {
            if (!scope->anchor_) {
                void* root = scope->resolve_();
                if (!root) break;
                auto storage = std::make_unique<AnchorStorage>(state.mmdVersion);
                storage->anchor.Set(root);
                scope->anchor_ = std::move(storage);
            }
            return static_cast<HMODULE>(scope->anchor_->anchor.base);
        } catch (...) { break; }
    }
    return static_cast<HMODULE>(state.unavailable.base);
}

namespace {
HostQuery HostName(LPCWSTR name) noexcept {
    if (!name) return HostQuery::Unnamed;
    if (detail::EqualsIgnoreCase(name, L"MikuMikuDance.exe")) return HostQuery::Exe;
    return detail::EqualsIgnoreCase(name, L"MikuMikuDance") ? HostQuery::Stem : HostQuery::Other;
}
HostQuery HostName(LPCSTR name) noexcept {
    if (!name) return HostQuery::Unnamed;
    if (detail::EqualsIgnoreCase(name, "MikuMikuDance.exe")) return HostQuery::Exe;
    return detail::EqualsIgnoreCase(name, "MikuMikuDance") ? HostQuery::Stem : HostQuery::Other;
}
}

__declspec(noinline) HMODULE WINAPI LegacyMainDataBinding::ModuleHandleA(LPCSTR name, void* opaque, const void* caller) {
    struct LastError {
        DWORD value = 0;
        bool valid = false;
        ~LastError() { if (valid) SetLastError(value); }
    } lastError;
    const auto& context = *static_cast<State::Context*>(opaque);
    auto state = context.owner.lock();
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        if (state) ++state->forwarding;
    }
    if (!state) return NativeModuleHandleA()(name);
    struct Forwarding {
        State& state;
        ~Forwarding() {
            std::lock_guard<std::mutex> lock(State::mutex);
            --state.forwarding;
        }
    } forwarding{*state};
    const auto& entry = state->imports[context.index];
    const auto target = reinterpret_cast<ModuleFunctionA>(entry.route ? entry.route->Target() : entry.original);
    const bool hackAlias = IsHackAliasRedirectA(name);
    const auto query = hackAlias ? "MMDFacade.dll" : RedirectLegacyModuleNameA(name, state->redirectProviderName);
    const auto result = target(query);
    lastError.value = GetLastError(); lastError.valid = true;
    if (hackAlias && result) return HackAliasHandle(result);
    return state->Query(result, HostName(name), true, caller, lastError.value);
}

__declspec(noinline) HMODULE WINAPI LegacyMainDataBinding::ModuleHandle(LPCWSTR name, void* opaque, const void* caller) {
    struct LastError {
        DWORD value = 0;
        bool valid = false;
        ~LastError() { if (valid) SetLastError(value); }
    } lastError;
    const auto& context = *static_cast<State::Context*>(opaque);
    auto state = context.owner.lock();
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        if (state) ++state->forwarding;
    }
    if (!state) return NativeModuleHandle()(name);
    struct Forwarding {
        State& state;
        ~Forwarding() {
            std::lock_guard<std::mutex> lock(State::mutex);
            --state.forwarding;
        }
    } forwarding{*state};
    // Keep the actual SDK return address in this outer adapter. A plugin hook
    // can forward to its native original without losing the getter identity.
    // Call outside the registry lock: hooks can enter another getter or retire
    // this binding. Custom module results remain the plugin's own result.
    const auto& entry = state->imports[context.index];
    const auto target = reinterpret_cast<ModuleFunction>(entry.route ? entry.route->Target() : entry.original);
    const bool hackAlias = IsHackAliasRedirectW(name);
    const auto query = hackAlias ? L"MMDFacade.dll" : RedirectLegacyModuleNameW(name, state->redirectProviderName);
    const auto result = target(query);
    lastError.value = GetLastError(); lastError.valid = true;
    if (hackAlias && result) return HackAliasHandle(result);
    return state->Query(result, HostName(name), false, caller, lastError.value);
}

HMODULE LegacyMainDataBinding::State::Query(HMODULE result, HostQuery request, bool ansi,
                                             const void* caller, DWORD error) {
    if (request == HostQuery::Other) return result;
    const char* reason = "custom-result";
    const auto kind = request == HostQuery::Unnamed && result != executable ?
        GetterKind::None : Getter(caller, reason);
    if (kind == GetterKind::Version &&
        (versionRead == VersionRead::Isolated || thread != GetCurrentThreadId()))
        return static_cast<HMODULE>(unavailable.base);
    // A single handle may be reused after checking the image/version. All
    // recognized reads must observe the same scene admission and lifetime.
    const auto view = kind == GetterKind::None ? result : AcquireAnchor(this);
    if (log && thread == GetCurrentThreadId() && !limitReported) {
        const auto delta = reinterpret_cast<uintptr_t>(caller) - reinterpret_cast<uintptr_t>(image.base);
        const DWORD rva = delta < image.size ? static_cast<DWORD>(delta) : MAXDWORD;
        const bool ready = kind != GetterKind::None && view == active.base && *active.Slot();
        Report({rva, result ? ERROR_SUCCESS : error, kind, request, result, ansi, ready}, reason);
    }
    return view;
}

void LegacyMainDataBinding::State::Report(const Observation& q, const char* reason) noexcept try {
    // Report once per call site and outcome. Keep the ordinary and recognized
    // uses separate, including transitions from an unavailable to a live root.
    for (const auto& seen : logged)
        if (seen.rva == q.rva && seen.kind == q.kind && seen.request == q.request && seen.ansi == q.ansi &&
            seen.native == q.native && seen.ready == q.ready && seen.error == q.error) return;
    if (logged.size() >= 32) {
        limitReported = true;
        log("GetModuleHandle log limit reached (32 unique queries)");
        return;
    }
    logged.push_back(q);
    const char* request = q.request == HostQuery::Unnamed ? "NULL" :
                          q.request == HostQuery::Exe ? "MikuMikuDance.exe" : "MikuMikuDance";
    const char* native = !q.native ? "NULL" : q.native == executable ? "EXE" :
                         q.native == NativeModuleHandle()(L"MMDFacade.dll") ? "MMDFacade.dll" : "other";
    const char* message = "ordinary host module query forwarded";
    if (q.kind == GetterKind::Version) message = q.ready ? "version query: scene available" : "version query: scene unavailable";
    if (q.kind == GetterKind::Header) message = q.ready ? "header query: scene available" : "header query: scene unavailable";
    if (q.kind == GetterKind::Root) message = q.ready ? "root query: scene available" : "root query: scene unavailable";
    char location[16] = "external";
    if (q.rva != MAXDWORD) std::snprintf(location, sizeof(location), "0x%lX", q.rva);
    char line[320]{};
    std::snprintf(line, sizeof(line), "%s api=GetModuleHandle%c request=%s callerRva=%s native=%s returned=%s reason=%s error=%lu",
        message, q.ansi ? 'A' : 'W', request, location, native,
        q.kind == GetterKind::None ? native : q.ready ? "scene-view" : "empty-view", reason, q.error);
    log(line);
} catch (...) {}

HMODULE LegacyMainDataBinding::State::AcquireAnchor(State* state) {
    std::shared_ptr<const Resolver> resolver;
    uint64_t publication = 0;
    if (state->thread != GetCurrentThreadId()) {
        std::shared_ptr<const Listener> listener;
        {
            std::lock_guard<std::mutex> lock(State::mutex);
            if (state->retired) return static_cast<HMODULE>(state->unavailable.base);
            // An explicit Effect scope is authoritative, including a denial.
            if (!WorkerScope::top_) listener = state->listener;
        }
        auto view = static_cast<HMODULE>(state->unavailable.base);
        if (!listener) view = WorkerScope::Lookup(*state);
        else try {
            if (auto* root = (*listener)()) {
                thread_local Anchor anchor(state->mmdVersion);
                if (*anchor.Slot() != root) anchor.Set(root);
                view = static_cast<HMODULE>(anchor.base);
            }
        } catch (...) {}
        std::lock_guard<std::mutex> lock(State::mutex);
        return state->retired ? static_cast<HMODULE>(state->unavailable.base) : view;
    }
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        if (state->retired || state->resolving)
            return static_cast<HMODULE>(state->unavailable.base);
        if (!state->resolver) return static_cast<HMODULE>(state->active.base);
        resolver = state->resolver;
        publication = state->publication;
        state->resolving = true;
    }

    // Acquisition may enter another binding or stop/reconfigure this one.
    // Never execute it, or release its captured owners, under the registry lock.
    std::shared_ptr<void> root, previous;
    bool resolved = false;
    try { root = (*resolver)(); resolved = true; } catch (...) {}
    HMODULE view = static_cast<HMODULE>(state->unavailable.base);
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        if (resolved && !state->retired && state->publication == publication) {
            try {
                state->active.Set(root.get());
                previous = std::move(state->published);
                state->published = std::move(root);
                view = static_cast<HMODULE>(state->active.base);
            } catch (...) {
                // A failed anchor update must not expose the earlier root.
                // All owners remain retained until withdrawal or a retry.
            }
        }
    }
    // Deleters and captured resolver owners can themselves retire/reconfigure
    // this binding. Keep acquisition marked in flight until all such releases
    // finish, otherwise they could free the anchor just before the SDK reads it.
    previous.reset();
    root.reset();
    resolver.reset();
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        state->resolving = false;
        if (state->retired || state->publication != publication)
            view = static_cast<HMODULE>(state->unavailable.base);
    }
    return view;
}

LegacyMainDataBinding::LegacyMainDataBinding(HMODULE plugin, bool allowMissingImport,
                                             bool redirectProviderName, LegacyMmdVersion version,
                                             VersionRead versionRead, QueryLog log) {
    auto state = std::make_shared<State>(version);
    state->versionRead = versionRead;
    state->log = std::move(log);
    state->redirectProviderName = redirectProviderName;
    Require(plugin && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(plugin), &state->module) && state->module == plugin,
        "legacy getter: invalid module");
    AnchorRegistry::Instance().RegisterModule(plugin, version);
    MODULEINFO info{};
    Require(GetModuleInformation(GetCurrentProcess(), plugin, &info, sizeof(info)) != 0,
            "legacy getter: cannot inspect module");
    state->image = {static_cast<unsigned char*>(info.lpBaseOfDll), info.SizeOfImage};
    const auto& image = state->image;
    const auto* dos = image.At<IMAGE_DOS_HEADER>(0);
    Require(dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew >= 0, "legacy getter: DOS header");
    const auto* nt = image.At<IMAGE_NT_HEADERS64>(dos->e_lfanew);
    Require(nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
            (nt->FileHeader.Characteristics & IMAGE_FILE_DLL) && nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
            nt->FileHeader.SizeOfOptionalHeader >= sizeof(IMAGE_OPTIONAL_HEADER64), "legacy getter: AMD64 DLL required");
    const auto sectionRva = size_t(dos->e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader;
    const auto* sections = image.At<IMAGE_SECTION_HEADER>(sectionRva, nt->FileHeader.NumberOfSections);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (!(sections[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const auto start = size_t(sections[i].VirtualAddress), size = size_t(sections[i].Misc.VirtualSize);
        Require(start <= image.size && size <= image.size - start, "legacy getter: code section range");
        state->codeRanges.emplace_back(reinterpret_cast<uintptr_t>(image.base) + start,
                                       reinterpret_cast<uintptr_t>(image.base) + start + size);
    }
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (allowMissingImport && !directory.VirtualAddress && !directory.Size) return;
    Require(directory.VirtualAddress && directory.Size >= sizeof(IMAGE_IMPORT_DESCRIPTOR), "legacy getter: imports missing");
    const auto* descriptors = image.At<IMAGE_IMPORT_DESCRIPTOR>(directory.VirtualAddress, directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR));
    bool terminated = false;
    auto* originalW = reinterpret_cast<void*>(NativeModuleHandle());
    auto* originalA = reinterpret_cast<void*>(NativeModuleHandleA());
    for (size_t i = 0; i < directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR); ++i) {
        const auto& descriptor = descriptors[i];
        if (!descriptor.Name && !descriptor.FirstThunk && !descriptor.OriginalFirstThunk) { terminated = true; break; }
        Require(descriptor.OriginalFirstThunk && descriptor.FirstThunk, "legacy getter: import names missing");
        for (size_t index = 0;; ++index) {
            const auto value = image.At<IMAGE_THUNK_DATA64>(descriptor.OriginalFirstThunk + index * sizeof(IMAGE_THUNK_DATA64))->u1.AddressOfData;
            if (!value) break;
            if (IMAGE_SNAP_BY_ORDINAL64(value)) continue;
            const bool isW = image.Name(size_t(value) + offsetof(IMAGE_IMPORT_BY_NAME, Name), "GetModuleHandleW");
            const bool isA = !isW && image.Name(size_t(value) + offsetof(IMAGE_IMPORT_BY_NAME, Name), "GetModuleHandleA");
            if (!isW && !isA) continue;
            auto** slot = image.At<void*>(descriptor.FirstThunk + index * sizeof(void*));
            Require(*slot == (isW ? originalW : originalA), "legacy getter: module handle import already hooked");
            state->imports.push_back({slot, *slot, isA});
        }
    }
    Require(terminated, "legacy getter: unterminated imports");
    if (allowMissingImport && state->imports.empty()) return;
    Require(!state->imports.empty(), "legacy getter: ordinary GetModuleHandleW import required");
    state->active.Set(nullptr); state->unavailable.Set(nullptr);
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        Require(State::bindings.emplace(reinterpret_cast<uintptr_t>(plugin), state).second,
                "legacy getter: module already bound");
    }
    state_ = std::move(state);
    try {
        for (auto& entry : state_->imports) {
            entry.context = std::make_shared<State::Context>();
            entry.context->owner = state_;
            entry.context->index = size_t(&entry - state_->imports.data());
            entry.context->code = ModuleEntry(entry.context.get(),
                entry.ansi ? reinterpret_cast<void*>(&ModuleHandleA) : reinterpret_cast<void*>(&ModuleHandle));
            const auto adapter = entry.context->code.get();
            DWORD protection = 0;
            Require(VirtualProtect(entry.slot, sizeof(void*), PAGE_READWRITE, &protection) != 0,
                    "legacy getter: cannot bind import");
            auto* previous = InterlockedCompareExchangePointer(entry.slot, adapter, entry.original);
            DWORD ignored = 0;
            const bool restored = VirtualProtect(entry.slot, sizeof(void*), protection, &ignored) != 0;
            Require(previous == entry.original && restored, "legacy getter: import changed during binding");
            entry.route = std::make_unique<LegacyImportRoute>(entry.slot, adapter, entry.original, entry.context);
        }
    } catch (...) { Unbind(); throw; }
}

LegacyMainDataBinding::~LegacyMainDataBinding() { Unbind(); }
void LegacyMainDataBinding::Publish(void* root) {
    std::shared_ptr<const Resolver> resolver;
    std::shared_ptr<void> previous;
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        Require(state_ && !state_->retired && state_->thread == GetCurrentThreadId(),
                "legacy getter: publication thread or lifetime");
        Require(state_->publication != UINT64_MAX, "legacy getter: publication epoch exhausted");
        state_->active.Set(root);
        ++state_->publication;
        resolver = std::move(state_->resolver);
        previous = std::move(state_->published);
    }
}
void LegacyMainDataBinding::SetResolver(Resolver value) {
    auto replacement = value ? std::make_shared<const Resolver>(std::move(value)) : nullptr;
    std::shared_ptr<const Resolver> previous;
    std::shared_ptr<void> root;
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        Require(state_ && !state_->retired && state_->thread == GetCurrentThreadId(),
                "legacy getter: resolver thread or lifetime");
        Require(state_->publication != UINT64_MAX, "legacy getter: publication epoch exhausted");
        state_->active.Set(nullptr);
        ++state_->publication;
        previous = std::move(state_->resolver);
        root = std::move(state_->published);
        state_->resolver = std::move(replacement);
    }
}
void LegacyMainDataBinding::SetListener(Listener value) {
    auto next = value ? std::make_shared<const Listener>(std::move(value)) : nullptr;
    std::lock_guard<std::mutex> lock(State::mutex);
    Require(state_ && !state_->retired && state_->thread == GetCurrentThreadId(),
            "legacy getter: listener thread or lifetime");
    state_->listener.swap(next);
}
bool LegacyMainDataBinding::Unbind() noexcept {
    if (!state_) return true;
    bool restored = true;
    std::shared_ptr<const Resolver> resolver;
    std::shared_ptr<void> root;
    {
        std::lock_guard<std::mutex> lock(State::mutex);
        state_->retired = true;
        resolver = std::move(state_->resolver);
        root = std::move(state_->published);
        for (const auto& entry : state_->imports)
            if (entry.route && !entry.route->Retire()) restored = false;
        // The SDK dereferences our returned anchor after this shim returns.
        // A resolver that retires itself cannot free that anchor yet. Keep its
        // registry/module lease until an explicit retry after the call drains.
        if (state_->resolving || state_->forwarding || !restored) return false;

        // Retired lookups select the immutable unavailable anchor immediately.
        for (const auto& entry : state_->imports) {
            const auto adapter = entry.context ? entry.context->code.get() : nullptr;
            if (!adapter) continue; // Constructor failed before this entry was installed.
            DWORD protection = 0;
            if (!VirtualProtect(entry.slot, sizeof(void*), PAGE_READWRITE, &protection)) { restored = false; continue; }
            auto* previous = InterlockedCompareExchangePointer(entry.slot, entry.original, adapter);
            DWORD ignored = 0;
            restored &= VirtualProtect(entry.slot, sizeof(void*), protection, &ignored) != 0;
            // A later hook may chain to us. Retain the null-root binding until
            // that hook is removed; overwriting it would break its ownership.
            restored &= previous == adapter || previous == entry.original;
        }
        if (restored) State::bindings.erase(reinterpret_cast<uintptr_t>(state_->module));
    }
    if (restored) state_.reset();
    return restored;
}

void RegisterLegacyModuleVersion(HMODULE module, LegacyMmdVersion version) noexcept {
    AnchorRegistry::Instance().RegisterModule(module, version);
}

void UnregisterLegacyModuleVersion(HMODULE module) noexcept {
    AnchorRegistry::Instance().UnregisterModule(module);
}

double QueryActiveLegacyVersion() noexcept {
    return AnchorRegistry::Instance().ActiveVersion();
}

double QueryLegacyVersionForCaller(LPCVOID callerAddress) noexcept {
    return AnchorRegistry::Instance().VersionForCaller(callerAddress);
}

bool QueryLegacyAnchor(HMODULE module, LegacyAnchorInfo& out) noexcept {
    return AnchorRegistry::Instance().FindExact(module, out);
}

bool QueryLegacyAnchorByAddress(LPCVOID address, LegacyAnchorInfo& out) noexcept {
    return AnchorRegistry::Instance().FindByAddress(address, out);
}
}
