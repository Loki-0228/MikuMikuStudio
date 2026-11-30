#pragma once
#include <windows.h>
#include <cstddef>

// Private provider/host control ABI. HookEffect's public declarations stay
// identical to mmd_plugin.h; these controls manage MMS package lifetimes.
namespace mikumikustudio::legacy_mmd_plugin {
struct EffectHookOwner {
    using BeginCallback = bool(__cdecl*)(void*, void**);
    using EndCallback = bool(__cdecl*)(void*, bool);
    using SetCallbacks = bool(__cdecl*)(void*, BeginCallback, EndCallback);
    using PrepareCallback = void(__cdecl*)(void*);
    using SetPreparation = bool(__cdecl*)(void*, PrepareCallback);
    using Register = bool(__cdecl*)(void*, const HMODULE*, size_t, HWND, UINT);
    using Retire = bool(__cdecl*)(void*);
    using Forget = bool(__cdecl*)(void*);
    using Pending = bool(__cdecl*)(void*);
    Register registerOwner = nullptr;
    Retire retireOwner = nullptr;
    Forget forgetOwner = nullptr;
    Pending pendingOwner = nullptr;
    SetCallbacks setCallbacks = nullptr;
    SetPreparation setPreparation = nullptr;
    void* token = nullptr;

    bool Bind(HMODULE provider, void* owner, const HMODULE* modules, size_t count, HWND window, UINT message) {
        registerOwner = reinterpret_cast<Register>(GetProcAddress(provider, "MMSRegisterLegacyEffectOwner"));
        retireOwner = reinterpret_cast<Retire>(GetProcAddress(provider, "MMSRetireLegacyEffectOwner"));
        forgetOwner = reinterpret_cast<Forget>(GetProcAddress(provider, "MMSForgetLegacyEffectOwner"));
        pendingOwner = reinterpret_cast<Pending>(GetProcAddress(provider, "MMSLegacyEffectOwnerPending"));
        setCallbacks = reinterpret_cast<SetCallbacks>(GetProcAddress(provider, "MMSSetLegacyEffectOwnerCallbacks"));
        setPreparation = reinterpret_cast<SetPreparation>(GetProcAddress(provider, "MMSSetLegacyEffectWorkerPreparation"));
        if (!registerOwner || !retireOwner || !forgetOwner || !pendingOwner) return false;
        if (!registerOwner(owner, modules, count, window, message)) return false;
        token = owner;
        return true;
    }
    bool RetireNow() const noexcept { return !token || retireOwner(token); }
    bool PendingNow() const noexcept { return token && pendingOwner(token); }
    bool SetCallbackBoundary(BeginCallback begin, EndCallback end, PrepareCallback prepare) const noexcept {
        return token && setCallbacks && setCallbacks(token, begin, end) && (!setPreparation || setPreparation(token, prepare));
    }
    ~EffectHookOwner() { if (token) forgetOwner(token); }
    EffectHookOwner() = default;
    EffectHookOwner(const EffectHookOwner&) = delete;
    EffectHookOwner& operator=(const EffectHookOwner&) = delete;
};
}
