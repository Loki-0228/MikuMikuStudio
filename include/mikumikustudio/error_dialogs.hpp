#pragma once

namespace mikumikustudio::runtime_log {
// Selected before startup. Applies to host-owned informational error boxes.
void DisableErrorDialogs() noexcept;
bool ErrorDialogsEnabled() noexcept;

// A partially initialized main window cannot safely run project recovery.
// Persist the startup diagnostics and preserve the WM_CREATE failure exit code.
[[noreturn]] void ExitOnWindowInitFailure() noexcept;
}
