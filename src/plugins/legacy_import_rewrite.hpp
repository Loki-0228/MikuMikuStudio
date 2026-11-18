#pragma once
#include <windows.h>
#include <memory>
#include <vector>

namespace mikumikustudio::plugins {
// The IAT part of RewriteFunction. The caller must separately revoke callbacks
// and drain executing plugin code before destroying its objects or unloading it.
// Restore only proves withdrawal from these slots, not callback quiescence.
class LegacyImportRewrite {
public:
    // Snapshot currently loaded images in Toolhelp order. Temporary references
    // protect enumeration/inspection; only matching importers survive in the
    // prepared batch. Later-loaded modules require a separate rewrite request.
    static std::unique_ptr<LegacyImportRewrite> PrepareProcess(const char* module,
        const char* function, void* replacement, int ordinal = -1);
    LegacyImportRewrite(const std::vector<HMODULE>& images, const char* module,
        const char* function, void* replacement, int ordinal = -1);
    ~LegacyImportRewrite();
    LegacyImportRewrite(const LegacyImportRewrite&) = delete;
    LegacyImportRewrite& operator=(const LegacyImportRewrite&) = delete;

    size_t SlotCount() const noexcept;
    // Upstream returns the previous address from the last matching image.
    void* Original() const noexcept;
    // A stale plan is rejected before writing. Failure after a store attempts
    // rollback; the caller must still check Restore before releasing ownership.
    bool Install() noexcept;
    bool Restore() noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
