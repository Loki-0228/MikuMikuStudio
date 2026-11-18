#pragma once
#include "mikumikustudio/menu_command_ids.hpp"
#include <bitset>
#include <mutex>

namespace mikumikustudio::legacy_mmd_plugin {
class MenuIds {
    friend class MenuIdAllocator;
    static constexpr unsigned first = menu_command_ids::kLegacyObserverFirst;
    static constexpr unsigned count = menu_command_ids::kLegacyObserverLimit - first;
    std::bitset<count> owned_;
    mutable std::mutex mutex_;

public:
    bool OwnsMessage(unsigned id) const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return menu_command_ids::IsLegacyObserver(id) && owned_[id - first];
    }
    bool ObservesCommand(unsigned id, unsigned notification, bool hasControl, bool isMainWindow) const noexcept {
        return isMainWindow && !hasControl && notification == 0 &&
            OwnsMessage(id);
    }

    template<class Remove>
    void RemoveAll(Remove remove) {
        std::bitset<count> retired;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            retired = owned_;
            owned_.reset();
        }
        for (unsigned i = 0; i < count; ++i)
            if (retired[i]) remove(first + i);
    }

    bool Any() const noexcept { std::lock_guard<std::mutex> lock(mutex_); return owned_.any(); }
};

// One allocator per process lifetime. Retired IDs and IDs already in the
// menu are skipped permanently so a queued command cannot change owners.
class MenuIdAllocator {
    unsigned next_ = menu_command_ids::kLegacyObserverFirst;
    std::bitset<MenuIds::count> used_;
    std::mutex mutex_;

public:
    MenuIdAllocator() {
        for (unsigned id = MenuIds::first; id < menu_command_ids::kLegacyObserverLimit; ++id)
            if (menu_command_ids::IsLegacyReservedForHost(id)) used_[id - MenuIds::first] = true;
    }

    template<class IsInUse>
    bool Reserve(MenuIds& owner, int first, int last, IsInUse isInUse) {
        std::scoped_lock lock(mutex_, owner.mutex_);
        if (first < int(MenuIds::first) || last < first ||
            last >= int(menu_command_ids::kLegacyObserverLimit)) return false;
        // Preflight the entire inclusive interval. A collision must not claim
        // the free prefix of a failed reservation.
        for (unsigned id = unsigned(first); id <= unsigned(last); ++id)
            if (used_[id - MenuIds::first] || isInUse(id)) return false;
        for (unsigned id = unsigned(first); id <= unsigned(last); ++id) {
            used_[id - MenuIds::first] = true;
            owner.owned_[id - MenuIds::first] = true;
        }
        return true;
    }

    template<class IsInUse>
    int Allocate(MenuIds& owner, IsInUse isInUse) {
        std::scoped_lock lock(mutex_, owner.mutex_);
        while (next_ < menu_command_ids::kLegacyObserverLimit) {
            const unsigned id = next_++;
            if (used_[id - MenuIds::first]) continue;
            used_[id - MenuIds::first] = true;
            if (isInUse(id)) continue;
            owner.owned_[id - MenuIds::first] = true;
            return static_cast<int>(id);
        }
        return -1;
    }
};
}
