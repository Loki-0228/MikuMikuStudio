#include "legacy_main_data_binding.hpp"
#include "legacy_import_route.hpp"
#include <Psapi.h>
#include <intrin.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace mikumikustudio::plugins {
namespace {
constexpr size_t rootRva = 0x1445F8;
void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
using ModuleFunction = HMODULE(WINAPI*)(LPCWSTR);
ModuleFunction NativeModuleHandle() {
    // Resolve before installing the adapter. Its ordinary fallback must not
    // recurse through a process-wide hook of this host's own IAT.
    static const auto value = reinterpret_cast<ModuleFunction>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetModuleHandleW"));
    Require(value != nullptr, "legacy getter: system module query unavailable");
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

struct Anchor {
    void* base = nullptr;
    Anchor() {
        base = VirtualAlloc(nullptr, rootRva + sizeof(void*), MEM_RESERVE, PAGE_NOACCESS);
        Require(base != nullptr, "legacy getter: cannot reserve anchor");
        SYSTEM_INFO info{}; GetSystemInfo(&info);
        auto* page = static_cast<unsigned char*>(base) + rootRva / info.dwPageSize * info.dwPageSize;
        if (!VirtualAlloc(page, info.dwPageSize, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(base, 0, MEM_RELEASE); base = nullptr;
            throw std::runtime_error("legacy getter: cannot commit anchor");
        }
    }
    ~Anchor() { if (base) VirtualFree(base, 0, MEM_RELEASE); }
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

bool GetterUse(const unsigned char* code, size_t available) noexcept {
    // These are x64 instructions consuming GetModuleHandleW's RAX return.
    // The return address is a live instruction boundary, not a byte-pattern
    // search through arbitrary executable data. Require the exact SDK RVA.
    uint32_t offset = 0;
    if (available >= 7 && (code[0] == 0x48 || code[0] == 0x4C) &&
        (code[1] == 0x8D || code[1] == 0x8B) && (code[2] & 0xC7) == 0x80) {
        std::memcpy(&offset, code + 3, sizeof(offset));
        return offset == rootRva;
    }
    if (available >= 6 && code[0] == 0x48 && code[1] == 0x05) {
        std::memcpy(&offset, code + 2, sizeof(offset));
        return offset == rootRva;
    }
    if (available >= 7 && code[0] == 0x48 && code[1] == 0x81 && code[2] == 0xC0) {
        std::memcpy(&offset, code + 3, sizeof(offset));
        return offset == rootRva;
    }
    return false;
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
        std::shared_ptr<Context> context;
        std::unique_ptr<LegacyImportRoute> route;
    };
    HMODULE module = nullptr;
    DWORD thread = GetCurrentThreadId();
    Image image{};
    Anchor active, unavailable;
    std::vector<Import> imports;
    std::vector<std::pair<uintptr_t, uintptr_t>> codeRanges;
    bool retired = false;
    bool resolving = false;
    size_t forwarding = 0;
    HMODULE executable = NativeModuleHandle()(nullptr);
    bool redirectProviderName = false;
    uint64_t publication = 0;
    std::shared_ptr<const Resolver> resolver;
    std::shared_ptr<void> published;

    // The registry retains failed restorations, including their module pin.
    static std::mutex& mutex;
    static std::map<uintptr_t, std::shared_ptr<State>>& bindings;
    ~State() { if (module) FreeLibrary(module); }
    bool Getter(const void* address) const noexcept {
        const auto value = reinterpret_cast<uintptr_t>(address);
        for (const auto& range : codeRanges) {
            if (value >= range.first && value < range.second) {
                const auto bytes = (std::min)(size_t(7), size_t(range.second - value));
                return Readable(address, bytes) && GetterUse(static_cast<const unsigned char*>(address), bytes);
            }
        }
        return false;
    }
};
// Failed teardown can leave a later foreign hook chained through this shim.
// Keep its registry and module pins through CRT destruction/DLL detach too.
std::mutex& LegacyMainDataBinding::State::mutex = *new std::mutex;
std::map<uintptr_t, std::shared_ptr<LegacyMainDataBinding::State>>& LegacyMainDataBinding::State::bindings =
    *new std::map<uintptr_t, std::shared_ptr<LegacyMainDataBinding::State>>;

struct LegacyMainDataBinding::WorkerScope::AnchorStorage { Anchor anchor; };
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
                auto storage = std::make_unique<AnchorStorage>();
                storage->anchor.Set(root);
                scope->anchor_ = std::move(storage);
            }
            return static_cast<HMODULE>(scope->anchor_->anchor.base);
        } catch (...) { break; }
    }
    return static_cast<HMODULE>(state.unavailable.base);
}

__declspec(noinline) HMODULE WINAPI LegacyMainDataBinding::ModuleHandle(LPCWSTR name, void* opaque, const void* caller) {
    struct LastError {
        DWORD value = 0;
        bool valid = false;
        ~LastError() { if (valid) SetLastError(value); }
    } lastError;
    const auto& context = *static_cast<State::Context*>(opaque);
    auto state = context.owner.lock();
    std::shared_ptr<const Resolver> resolver;
    uint64_t publication = 0;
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
    const auto query = state->redirectProviderName && name && _wcsicmp(name, L"MMDPlugin.dll") == 0
        ? L"MMDFacade.dll" : name;
    const auto result = target(query);
    lastError.value = GetLastError(); lastError.valid = true;
    if (name || result != state->executable || !state->Getter(caller)) return result;
    if (state->thread != GetCurrentThreadId()) {
        {
            std::lock_guard<std::mutex> lock(State::mutex);
            if (state->retired) return static_cast<HMODULE>(state->unavailable.base);
        }
        const auto view = WorkerScope::Lookup(*state);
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

LegacyMainDataBinding::LegacyMainDataBinding(HMODULE plugin, bool allowMissingImport, bool redirectProviderName) {
    auto state = std::make_shared<State>();
    state->redirectProviderName = redirectProviderName;
    Require(plugin && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(plugin), &state->module) && state->module == plugin,
        "legacy getter: invalid module");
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
    auto* original = reinterpret_cast<void*>(NativeModuleHandle());
    for (size_t i = 0; i < directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR); ++i) {
        const auto& descriptor = descriptors[i];
        if (!descriptor.Name && !descriptor.FirstThunk && !descriptor.OriginalFirstThunk) { terminated = true; break; }
        Require(descriptor.OriginalFirstThunk && descriptor.FirstThunk, "legacy getter: import names missing");
        for (size_t index = 0;; ++index) {
            const auto value = image.At<IMAGE_THUNK_DATA64>(descriptor.OriginalFirstThunk + index * sizeof(IMAGE_THUNK_DATA64))->u1.AddressOfData;
            if (!value) break;
            if (IMAGE_SNAP_BY_ORDINAL64(value)) continue;
            if (!image.Name(size_t(value) + offsetof(IMAGE_IMPORT_BY_NAME, Name), "GetModuleHandleW")) continue;
            auto** slot = image.At<void*>(descriptor.FirstThunk + index * sizeof(void*));
            Require(*slot == original, "legacy getter: module handle import already hooked");
            state->imports.push_back({slot, *slot});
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
            entry.context->code = ModuleEntry(entry.context.get(), reinterpret_cast<void*>(&ModuleHandle));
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
}
