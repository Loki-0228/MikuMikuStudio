#pragma once
#include <memory>

namespace mikumikustudio::plugins {
// A host adapter stays at the physical IAT entry while RewriteFunction changes
// its forwarding target. The adapter must invoke Target outside its own locks.
// Register only after publishing the adapter, with plugin callers drained.
class LegacyImportRoute {
public:
    struct State;
    // A generated host adapter supplies its executable storage/context owner.
    // Otherwise the rewrite engine pins the loaded module containing adapter.
    LegacyImportRoute(void** slot, void* adapter, void* original, std::shared_ptr<void> adapterOwner = {});
    ~LegacyImportRoute();
    LegacyImportRoute(const LegacyImportRoute&) = delete;
    LegacyImportRoute& operator=(const LegacyImportRoute&) = delete;
    void* Target() const noexcept;
    // Reject future installations; restoration of existing rewrites is allowed.
    // False means a forwarding hook still owns the target. Keep the adapter and
    // its context alive, restore those hooks, then retry before removing the IAT.
    bool Retire() noexcept;
private:
    std::shared_ptr<State> state_;
};
}
