#pragma once

namespace mikumikustudio::menu_command_ids {
// WM_COMMAND carries a 16-bit ID. All limits here are exclusive.
inline constexpr unsigned kNativeAbiFirst = 0xa000;
inline constexpr unsigned kNativeAbiLimit = 0xc000;
// The legacy SDK allocates WM_APP messages, also commonly used as menu IDs.
// This candidate range overlaps native menu IDs; the allocator reserves those
// and the host's fixed messages/commands before admitting any plugin request.
inline constexpr unsigned kLegacyObserverFirst = 0x8000;
inline constexpr unsigned kLegacyObserverLimit = 0xc000;
inline constexpr unsigned kPluginMenuFirst = 0xd000;
inline constexpr unsigned kPluginMenuLimit = 0xf000;

static_assert(kLegacyObserverFirst < kNativeAbiFirst &&
              kNativeAbiFirst < kNativeAbiLimit &&
              kNativeAbiLimit <= kLegacyObserverLimit &&
              kLegacyObserverLimit <= kPluginMenuFirst &&
              kPluginMenuFirst < kPluginMenuLimit &&
              kPluginMenuLimit <= 0x10000);

constexpr bool IsNativeAbi(unsigned id) noexcept {
    return id >= kNativeAbiFirst && id < kNativeAbiLimit;
}

constexpr bool IsLegacyObserver(unsigned id) noexcept {
    return id >= kLegacyObserverFirst && id < kLegacyObserverLimit;
}

constexpr bool IsLegacyReservedForHost(unsigned id) noexcept {
    // Internal messages (including save completion +0x537), device-selection
    // menus, AA/NVIDIA commands, MME commands and the native ABI menu pool.
    return (id >= 0x8000 && id < 0x8600) ||
           (id >= 34900 && id < 35000) ||
           (id >= 40000 && id < 0xa000) || IsNativeAbi(id);
}
}
