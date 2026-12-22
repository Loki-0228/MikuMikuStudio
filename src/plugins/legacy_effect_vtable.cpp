#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3dx9.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <type_traits>
#include <vector>
#include "legacy_effect_vtable.hpp"

namespace {
struct Owner {
    void* token;
    HWND window;
    UINT message;
    size_t calls = 0;
    bool retiring = false;
    mikumikustudio::legacy_mmd_plugin::EffectHookOwner::BeginCallback begin = nullptr;
    mikumikustudio::legacy_mmd_plugin::EffectHookOwner::EndCallback end = nullptr;
    mikumikustudio::legacy_mmd_plugin::EffectHookOwner::PrepareCallback prepare = nullptr;
};
struct Replacement {
    std::shared_ptr<Owner> owner;
    // A package can install a function exported by a different registered
    // package. Its DLL lease alone does not protect that package's objects.
    std::shared_ptr<Owner> codeOwner;
    void* function = nullptr;
    HMODULE module = nullptr;
    bool Uses(const std::shared_ptr<Owner>& candidate) const noexcept {
        return owner == candidate || codeOwner == candidate;
    }
    bool Retiring() const noexcept { return owner->retiring || (codeOwner && codeOwner->retiring); }
    ~Replacement() { if (module) FreeLibrary(module); }
};
struct Slot {
    void* original = nullptr;
    void* installed = nullptr;
    std::vector<std::shared_ptr<Replacement>> replacements;
};
struct Registry {
    std::mutex mutex;
    std::map<void*, std::shared_ptr<Owner>> owners;
    // Independent entry DLLs can import the same helper. A return address
    // inside that helper alone cannot identify an installing session.
    std::map<HMODULE, std::vector<std::shared_ptr<Owner>>> modules;
    std::shared_ptr<Owner> UniqueOwner(HMODULE module) const {
        const auto it = modules.find(module);
        if (it == modules.end() || it->second.size() != 1) return {};
        return it->second.front();
    }
    std::map<std::pair<void**, unsigned>, Slot> slots;
    std::array<void*, 79> firstOriginal{};
    std::array<bool, 79> initialized{};
};
Registry& State() {
    // Dispatch entries and original function addresses can be cached by other
    // DLLs. Their registry and pinned image mappings last until process exit.
    static auto* state = new Registry;
    return *state;
}
void Notify(const Owner& owner) noexcept {
    if (owner.window && owner.message) PostMessageW(owner.window, owner.message, 0, 0);
}
HMODULE ModuleAt(const void* address, bool pin = false) noexcept {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        (pin ? GET_MODULE_HANDLE_EX_FLAG_PIN : GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT),
        reinterpret_cast<LPCWSTR>(address), &module);
    return module;
}
bool Store(void** table, unsigned index, void* value) noexcept {
    DWORD protection = 0;
    if (!VirtualProtect(table + index, sizeof(void*), PAGE_READWRITE, &protection)) return false;
    InterlockedExchangePointer(table + index, value);
    DWORD ignored = 0;
    // A failed restoration must not cause an already-installed callback to
    // disappear from ownership bookkeeping. The pointer mutation did succeed.
    VirtualProtect(table + index, sizeof(void*), protection, &ignored);
    return true;
}
class Invocation {
    std::shared_ptr<Replacement> replacement_;
    struct Boundary {
        std::shared_ptr<Owner> owner;
        void* cookie = nullptr;
        bool entered = false;
    } boundaries_[2];
    void* original_ = nullptr;
    bool completed_ = false;
public:
    void* function = nullptr;
    Invocation(ID3DXEffect* effect, unsigned index) {
        auto& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        const auto found = state.slots.find({*reinterpret_cast<void***>(effect), index});
        if (found == state.slots.end()) return;
        function = original_ = found->second.original;
        for (auto it = found->second.replacements.rbegin(); it != found->second.replacements.rend(); ++it) {
            if ((*it)->Retiring()) continue;
            replacement_ = *it;
            function = replacement_->function;
            ++replacement_->owner->calls;
            if (replacement_->codeOwner) ++replacement_->codeOwner->calls;
            boundaries_[0].owner = replacement_->owner;
            boundaries_[1].owner = replacement_->codeOwner;
            break;
        }
    }
    void Enter() noexcept {
        // Owner call counts protect both packages before entering the host.
        // Host callbacks may query or retire owners, so never hold the mutex.
        for (auto& boundary : boundaries_) {
            if (!boundary.owner || !boundary.owner->begin) continue;
            try { boundary.entered = boundary.owner->begin(boundary.owner->token, &boundary.cookie); }
            catch (...) { boundary.entered = false; }
            if (!boundary.entered) {
                // An unavailable scene boundary must not run foreign code with
                // an unguarded getter. Preserve the native effect operation.
                Complete(false);
                function = original_;
                return;
            }
        }
    }
    bool Complete(bool accept) noexcept {
        if (completed_) return true;
        completed_ = true;
        bool valid = accept;
        for (auto it = std::rbegin(boundaries_); it != std::rend(boundaries_); ++it) {
            if (!it->entered) continue;
            try { if (!it->owner->end(it->cookie, valid)) valid = false; }
            catch (...) { valid = false; }
            it->entered = false;
        }
        return valid;
    }
    void Failed() noexcept {
        if (!replacement_) return;
        auto& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        replacement_->owner->retiring = true;
        if (replacement_->codeOwner) replacement_->codeOwner->retiring = true;
    }
    ~Invocation() {
        Complete(false);
        if (!replacement_) return;
        auto owner = replacement_->owner;
        auto codeOwner = replacement_->codeOwner;
        // Drop the callback module lease while its package is still counted
        // as active. Otherwise the UI could release the package first and
        // leave DLL detach to this worker thread after the notification.
        replacement_.reset();
        bool notify = false, notifyCode = false;
        {
            auto& state = State();
            std::lock_guard<std::mutex> lock(state.mutex);
            notify = --owner->calls == 0 && owner->retiring;
            if (codeOwner) notifyCode = --codeOwner->calls == 0 && codeOwner->retiring;
        }
        if (notify) Notify(*owner);
        if (notifyCode) Notify(*codeOwner);
    }
};
template<class R> R Failure() {
    if constexpr (std::is_same_v<R, HRESULT>) return E_FAIL;
    else return R{};
}
template<unsigned Index, class F> struct Dispatch;
template<unsigned Index, class R, class... Args>
struct Dispatch<Index, R(WINAPI*)(ID3DXEffect*, Args...)> {
    static R WINAPI Call(ID3DXEffect* effect, Args... args) {
        Invocation call(effect, Index);
        call.Enter();
        R result = Failure<R>();
        bool returned = false;
        if (call.function) {
            try { result = reinterpret_cast<R(WINAPI*)(ID3DXEffect*, Args...)>(call.function)(effect, args...); returned = true; }
            catch (...) { call.Failed(); }
        }
        if (!call.Complete(returned)) call.Failed();
        // Destroy a foreign exception before decrementing its package's last
        // active call. The UI may then safely stop and destroy that package.
        return result;
    }
};
void* Entry(unsigned index) {
    switch (index) {
#define MMS_EFFECT_METHOD(slot, name, result, parameters) \
    case slot: return reinterpret_cast<void*>(&Dispatch<slot, result(WINAPI*) parameters>::Call);
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
    default: return nullptr;
    }
}
}

extern "C" __declspec(dllexport) bool __cdecl MMSRegisterLegacyEffectOwner(
        void* token, const HMODULE* modules, size_t count, HWND window, UINT message) {
    try {
        if (!token || !modules || !count) return false;
        auto& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.owners.count(token)) return false;
        for (size_t i = 0; i < count; ++i) if (!modules[i]) return false;
        auto owner = std::make_shared<Owner>();
        owner->token = token; owner->window = window; owner->message = message;
        auto owners = state.owners;
        auto bindings = state.modules;
        owners.emplace(token, owner);
        for (size_t i = 0; i < count; ++i) {
            auto& users = bindings[modules[i]];
            if (users.empty() || users.back() != owner) users.push_back(owner);
        }
        state.owners.swap(owners);
        state.modules.swap(bindings);
        return true;
    } catch (...) { return false; }
}

extern "C" __declspec(dllexport) bool __cdecl MMSSetLegacyEffectOwnerCallbacks(void* token,
        mikumikustudio::legacy_mmd_plugin::EffectHookOwner::BeginCallback begin,
        mikumikustudio::legacy_mmd_plugin::EffectHookOwner::EndCallback end) {
    if (!begin || !end) return false;
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.owners.find(token);
    if (found == state.owners.end() || found->second->calls || found->second->retiring || found->second->begin) return false;
    found->second->begin = begin; found->second->end = end;
    return true;
}

extern "C" __declspec(dllexport) bool __cdecl MMSSetLegacyEffectWorkerPreparation(void* token,
        mikumikustudio::legacy_mmd_plugin::EffectHookOwner::PrepareCallback prepare) {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.owners.find(token);
    if (!prepare || found == state.owners.end() || found->second->calls ||
        found->second->retiring || found->second->prepare) return false;
    found->second->prepare = prepare;
    return true;
}

extern "C" __declspec(dllexport) void* __cdecl MMSInstallLegacyEffectHook(
        ID3DXEffect* effect, unsigned index, void* function, const void* caller) {
    // Releasing a superseded function's last module lease can run DLL detach.
    // Keep those entries alive until the registry lock has been released.
    std::vector<std::shared_ptr<Replacement>> superseded;
    try {
        if (!effect || index >= 79) return nullptr;
        const auto callerModule = ModuleAt(caller);
        std::shared_ptr<Owner> installing;
        mikumikustudio::legacy_mmd_plugin::EffectHookOwner::PrepareCallback prepare = nullptr;
        {
            auto& state = State();
            std::lock_guard<std::mutex> lock(state.mutex);
            installing = state.UniqueOwner(callerModule);
            if (!installing || installing->retiring) return nullptr;
            prepare = installing->prepare;
        }
        // The host may capture substantial scene data. No provider registry
        // lock is held, and publication below rechecks this exact owner.
        if (prepare && function) prepare(installing->token);
        auto** table = *reinterpret_cast<void***>(effect);
        if (!table || (reinterpret_cast<uintptr_t>(table) % alignof(void*))) return nullptr;
        // Image-backed shared vtables have a retainable lifetime independent
        // of any Effect instance's final Release. Heap/custom tables need a
        // separate ownership contract before they can be restored safely.
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(table + index, &memory, sizeof(memory)) || memory.Type != MEM_IMAGE ||
            memory.State != MEM_COMMIT || !ModuleAt(table, true)) return nullptr;
        auto replacement = std::make_shared<Replacement>();
        replacement->function = function;
        if (function && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(function), &replacement->module)) return nullptr;
        // GetModuleHandleEx takes the Windows loader lock. DLL detach may
        // query this registry, so all module lookup/retention must precede
        // the registry mutex. Validate the sampled slot again if inserting.
        const auto observed = *reinterpret_cast<void* const volatile*>(table + index);
        if (observed && !ModuleAt(observed, true)) return nullptr;
        // Other DLLs can cache a dispatch entry even after its package stops.
        if (!ModuleAt(reinterpret_cast<const void*>(&MMSInstallLegacyEffectHook), true)) return nullptr;
        auto& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.UniqueOwner(callerModule) != installing || installing->retiring) return nullptr;
        replacement->owner = installing;
        if (state.modules.count(replacement->module)) {
            const auto codeOwner = state.UniqueOwner(replacement->module);
            if (!codeOwner || codeOwner->retiring) return nullptr;
            if (codeOwner != installing) replacement->codeOwner = codeOwner;
        }
        auto [found, inserted] = state.slots.try_emplace({table, index});
        auto& slot = found->second;
        if (inserted) {
            if (!observed || *reinterpret_cast<void* const volatile*>(table + index) != observed) {
                state.slots.erase(found);
                return nullptr;
            }
            slot.original = observed;
            slot.installed = observed;
        }
        if (!state.initialized[index]) {
            state.firstOriginal[index] = slot.original;
            state.initialized[index] = true;
        }
        auto next = slot.replacements;
        for (const auto& previous : next)
            if (previous->owner == replacement->owner) superseded.push_back(previous);
        next.erase(std::remove_if(next.begin(), next.end(), [&](const auto& previous) {
            return previous->owner == replacement->owner;
        }), next.end());
        next.push_back(replacement);
        void* installed = function ? Entry(index) : nullptr;
        if (!Store(table, index, installed)) return nullptr;
        // Each installer owns only its latest replacement in this slot. An
        // older one must not revive when a newer callback dependency retires.
        // Active Invocation objects independently retain superseded entries.
        slot.replacements.swap(next);
        slot.installed = installed;
        return state.firstOriginal[index];
    } catch (...) { return nullptr; }
}

extern "C" __declspec(dllexport) bool __cdecl MMSRetireLegacyEffectOwner(void* token) {
    // Keep erased entries alive until after unlocking: their DLL detach code
    // can call provider APIs. No foreign code runs with the registry locked.
    std::vector<std::shared_ptr<Replacement>> removed;
    try {
        auto& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        const auto found = state.owners.find(token);
        if (found == state.owners.end()) return true;
        found->second->retiring = true;
        bool restored = true;
        for (auto& [key, slot] : state.slots) {
            if (std::none_of(slot.replacements.begin(), slot.replacements.end(),
                    [&](const auto& entry) { return entry->Uses(found->second); })) continue;
            auto remaining = slot.replacements;
            remaining.erase(std::remove_if(remaining.begin(), remaining.end(),
                [&](const auto& entry) { return entry->Uses(found->second); }), remaining.end());
            void* target = remaining.empty() ? slot.original :
                (remaining.back()->function ? Entry(key.second) : nullptr);
            // Do not overwrite a vtable independently changed by another hook
            // implementation after us. Cached dispatch entries still work.
            if (key.first[key.second] == slot.installed && !Store(key.first, key.second, target)) {
                restored = false;
                continue;
            }
            for (const auto& entry : slot.replacements)
                if (entry->Uses(found->second)) removed.push_back(entry);
            slot.replacements.swap(remaining);
            slot.installed = target;
        }
        return restored && found->second->calls == 0;
    } catch (...) { return false; }
}

extern "C" __declspec(dllexport) bool __cdecl MMSLegacyEffectOwnerPending(void* token) {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.owners.find(token);
    return found != state.owners.end() && found->second->retiring;
}
extern "C" __declspec(dllexport) bool __cdecl MMSForgetLegacyEffectOwner(void* token) {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.owners.find(token);
    if (found == state.owners.end()) return true;
    if (!found->second->retiring || found->second->calls) return false;
    for (const auto& [key, slot] : state.slots)
        for (const auto& replacement : slot.replacements)
            if (replacement->Uses(found->second)) return false;
    for (auto it = state.modules.begin(); it != state.modules.end();) {
        auto& users = it->second;
        users.erase(std::remove(users.begin(), users.end(), found->second), users.end());
        if (users.empty()) it = state.modules.erase(it); else ++it;
    }
    state.owners.erase(found);
    return true;
}

namespace mmp {
#define MMS_EFFECT_METHOD(slot, name, result, parameters) \
    using name##PF = result(WINAPI*) parameters; \
    __declspec(dllexport) name##PF name(ID3DXEffect* effect, name##PF function) { \
        return reinterpret_cast<name##PF>(MMSInstallLegacyEffectHook(effect, slot, \
            reinterpret_cast<void*>(function), _ReturnAddress())); \
    }
#include "legacy_effect_methods.inc"
#undef MMS_EFFECT_METHOD
}
