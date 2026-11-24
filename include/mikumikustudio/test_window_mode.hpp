#pragma once

#include "mikumikustudio/runtime_log.hpp"

namespace mikumikustudio::test_window_mode {
// Set once by WinMain after installing the background-mode activation hook.
inline bool background = false;

inline bool LogStillFailure(const char* operation, long status) noexcept {
    if (!background) return false;
    runtime_log::Write("STILL export failed: %s (0x%08lx)", operation, static_cast<unsigned long>(status));
    runtime_log::Trace("STILL export failed: %s (0x%08lx)", operation, static_cast<unsigned long>(status));
    return true;
}
}
