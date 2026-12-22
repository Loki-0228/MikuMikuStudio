#pragma once
#include <windows.h>

namespace mikumikustudio::legacy_dispatch_audit {
// The playback recorder attaches only on its own UI thread. Count nested
// notifications but time each outer dispatch once, including deferred cleanup.
struct Sample {
    long long ticks = 0, peak = 0, beforeDriver = 0;
    unsigned observed = 0, windows = 0, queued = 0, input = 0;
    unsigned refreshes = 0, workerSnapshots = 0, crossedFrames = 0;
};
inline thread_local Sample* current = nullptr;
inline thread_local unsigned long long interval = 0;

class Scope {
    LARGE_INTEGER start_{};
    unsigned long long interval_ = 0;
public:
    explicit Scope(unsigned Sample::*counter, bool outer) noexcept {
        if (!current) return;
        ++(current->*counter);
        if (outer) {
            interval_ = interval;
            QueryPerformanceCounter(&start_);
        }
    }
    ~Scope() {
        if (!start_.QuadPart || !current) return;
        if (interval_ != interval) { ++current->crossedFrames; return; }
        LARGE_INTEGER end{};
        QueryPerformanceCounter(&end);
        const auto duration = end.QuadPart - start_.QuadPart;
        current->ticks += duration;
        if (duration > current->peak) current->peak = duration;
    }
    Scope(const Scope&) = delete;
};
}
