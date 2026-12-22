#pragma once

#include <windows.h>

namespace mikumikustudio {

// Borrow only for the UI thread's next message wait. A dispatched message
// can replace the viewport, including its fence, event and sequence.
HANDLE ArmPlaybackFenceWake() noexcept;
HANDLE CurrentPlaybackFenceWake() noexcept;

class PlaybackFenceWake {
    HANDLE event_ = nullptr;
    UINT64 armed_ = 0;
public:
    PlaybackFenceWake() = default;
    PlaybackFenceWake(const PlaybackFenceWake&) = delete;
    PlaybackFenceWake& operator=(const PlaybackFenceWake&) = delete;
    ~PlaybackFenceWake() { if (event_) CloseHandle(event_); }

    HANDLE Current(UINT64 sequence) const noexcept {
        return sequence && sequence == armed_ ? event_ : nullptr;
    }

    // A dedicated auto-reset event cannot steal a synchronous readback or
    // teardown wake. Only the renderer owning this fence can arm it.
    template<class Fence>
    HANDLE Arm(Fence* fence, UINT64 sequence) noexcept {
        if (!fence || !sequence) return nullptr;
        if (Current(sequence)) return event_;
        if (!event_) event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        // A message can win the previous wait just before the GPU signals.
        if (!event_ || !ResetEvent(event_) ||
            FAILED(fence->SetEventOnCompletion(sequence, event_))) return nullptr;
        armed_ = sequence;
        return event_;
    }
};

} // namespace mikumikustudio
