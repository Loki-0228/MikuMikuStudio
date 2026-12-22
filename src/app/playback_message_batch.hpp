#pragma once

#include <cstdint>

namespace mikumikustudio {
class MMDApp;

namespace updates {
struct MessageBatch {
    static constexpr unsigned limit = 16;

    unsigned removed = 0;
    std::uint64_t startedUs = 0;

    // A pause may be followed by a resume in the very same queue.
    // Stop timing even after the first dispatch, but keep the hard limit.
    bool CheckPlayback(bool live) noexcept {
        if (!live) startedUs = 0;
        return startedUs && removed >= 2;
    }

    // Preserve batching for cheap input, and for a renderer that was already
    // behind at the start of this batch. Only split at a crossed deadline.
    bool CrossedDeadline(std::uint64_t nowUs, std::uint64_t dueUs, std::uint64_t retryUs) const noexcept {
        const auto deadline = dueUs < retryUs ? retryUs : dueUs;
        return removed >= 2 && startedUs && startedUs < deadline && nowUs >= deadline &&
               nowUs - startedUs >= 2000;
    }

    void Begin(MMDApp*) noexcept;
    bool ShouldYield(MMDApp*) noexcept;
};
}
}
