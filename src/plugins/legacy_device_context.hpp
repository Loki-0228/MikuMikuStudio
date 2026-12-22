#pragma once
#include <windows.h>
#include <psapi.h>
#include <cstdint>

namespace mikumikustudio::legacy_mmd_plugin {
// An MMD device client can ask for the current order before enumerating
// objects. Nested effect-engine calls still use their own registration map.
// Resolve the client range once, never enumerate modules during a draw.
struct DeviceClient {
    std::uintptr_t base = 0;
    DWORD size = 0;
    void Bind(HMODULE module) noexcept {
        MODULEINFO info{};
        if (GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))) {
            base = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
            size = info.SizeOfImage;
        }
    }
};
class DeviceCallbackScope {
    inline static thread_local const DeviceClient* current = nullptr;
    const DeviceClient* previous = current;
public:
    explicit DeviceCallbackScope(const DeviceClient& client) noexcept { current = &client; }
    ~DeviceCallbackScope() { current = previous; }
    DeviceCallbackScope(const DeviceCallbackScope&) = delete;
    static bool Active() noexcept { return current != nullptr; }
    static bool DirectQuery(const void* caller) noexcept {
        return current && reinterpret_cast<std::uintptr_t>(caller) - current->base < current->size;
    }
};
}
