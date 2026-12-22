#pragma once

#include "mikumikustudio/mmd_app.hpp"

#include <cstdint>

namespace mikumikustudio::timeline_scroll {
namespace detail {
// The UI thread owns one active editor. Keep its clock outside the saved
// application state so restoring an earlier first frame cannot revive a lease.
inline thread_local std::uint64_t revision = 1;
}

inline std::uint64_t Revision(const MMDApp&) noexcept {
    return detail::revision;
}

inline void Set(MMDApp& app, std::int32_t firstFrame) noexcept {
    auto& current = app.TimelineStartFrame();
    if (current == firstFrame) return;
    current = firstFrame;
    if (++detail::revision == 0) ++detail::revision;
}

inline void Restore(MMDApp& app, std::int32_t firstFrame, std::uint64_t revision) noexcept {
    app.TimelineStartFrame() = firstFrame;
    detail::revision = revision ? revision : 1;
}
} // namespace mikumikustudio::timeline_scroll
