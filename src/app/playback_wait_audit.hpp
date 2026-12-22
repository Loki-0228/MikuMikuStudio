#pragma once

#include <Windows.h>
#include <cstdio>
#include <vector>

namespace mikumikustudio::frame_rate::audit {

// UI thread only. Measure from a successful presentation to the *first*
// DriverTick. Retries, worker completions and nested message loops can cross
// a frame boundary, so a span must still belong to its starting interval.
class PlaybackWaitLog {
public:
    struct Entry {
        long long waitTicks = 0, gpuTicks = 0, begin = 0, enter = 0, returned = 0;
        unsigned waits = 0, timers = 0, messages = 0, timeouts = 0, failures = 0;
        unsigned delayUs = 0, viewportWakes = 0, coordinatorTimers = 0;
        const char* reason = "none";
        long long armBegin = 0, armEnd = 0;
        DWORD threadId = 0;
        long long eligibilityTicks = 0, peekTicks = 0, peakPeek = 0, dispatchTicks = 0, peakDispatch = 0;
        unsigned dispatched = 0, peakMessage = 0;
        unsigned deadlineResumes = 0, limitResumes = 0;
        long long resumeTicks = 0, peakResume = 0;
        UINT_PTR peakTimer = 0;

        void Wait(bool gpu, unsigned delay, long long start, long long call, long long end,
                  DWORD result, bool armed, long long armStart = 0, long long armStop = 0) noexcept {
            if (gpu) {
                gpuTicks += end - start;
                return;
            }
            waitTicks += end - start;
            ++waits;
            begin = start;
            enter = call;
            returned = end;
            delayUs = delay;
            // The final ordinary wait owns all these fields, including a
            // fallback after a successful arm earlier in the interval.
            armBegin = armed ? armStart : 0;
            armEnd = armed ? armStop : 0;
            threadId = armBegin ? GetCurrentThreadId() : 0;
            if (armed && result == WAIT_OBJECT_0) { ++timers; reason = "timer"; }
            else if (result == WAIT_OBJECT_0 + DWORD(armed)) { ++messages; reason = "message"; }
            else if (result == WAIT_TIMEOUT) { ++timeouts; reason = "timeout"; }
            else { ++failures; reason = "failed"; }
        }
        void Resume(long long ticks, bool deadline) noexcept {
            if (deadline) ++deadlineResumes;
            else ++limitResumes;
            resumeTicks += ticks;
            if (ticks > peakResume) peakResume = ticks;
        }
        void Peek(long long ticks) noexcept {
            peekTicks += ticks;
            if (ticks > peakPeek) peakPeek = ticks;
        }
        void Dispatch(long long ticks, UINT message, WPARAM parameter) noexcept {
            ++dispatched;
            dispatchTicks += ticks;
            if (ticks > peakDispatch) {
                peakDispatch = ticks;
                peakMessage = message;
                peakTimer = message == WM_TIMER ? parameter : 0;
            }
        }
    };

    bool TraceArming() const noexcept { return arming_; }
    void Enable(std::size_t capacity, bool sources = false, bool arming = false) {
        entries_.reserve(capacity);
        sources_ = sources;
        arming_ = arming;
    }
    void Stop() noexcept { if (active_ == this) active_ = nullptr; }
    void Append() noexcept {
        Stop();
        if (entries_.size() == entries_.capacity()) return;
        entries_.push_back(pending_);
        pending_ = {};
        if (entries_.size() < entries_.capacity()) active_ = this;
    }
    ~PlaybackWaitLog() { Stop(); }
    const Entry& operator[](std::size_t i) const noexcept { return entries_[i]; }

    struct Span {
        PlaybackWaitLog* log = active_;
        std::size_t interval = log ? log->entries_.size() : 0;
        Entry* Current() const noexcept {
            return log && active_ == log && interval == log->entries_.size() ? &log->pending_ : nullptr;
        }
    };

    // Lives for one loop iteration only. A safe point may present a frame
    // before the next Peek. Attach its duration to the resumed dispatch,
    // never to the sum of work before the next driver tick.
    struct Interruption {
        PlaybackWaitLog* log = nullptr;
        std::size_t interval = 0;
        long long start = 0;
        bool deadline = false;

        void Begin(bool crossed) noexcept {
            if (!active_ || !active_->sources_) return;
            LARGE_INTEGER t{};
            if (!QueryPerformanceCounter(&t)) return;
            log = active_;
            interval = log->entries_.size();
            start = t.QuadPart;
            deadline = crossed;
        }
        bool Matches(const Span& span) const noexcept {
            return log && log == span.log && (span.interval == interval || span.interval == interval + 1);
        }
    };

    // PeekMessageW can dispatch sent messages even when no MSG is removed.
    // Time it separately from filtering, shortcuts and DispatchMessageW.
    class Pump {
        Span span_;
        LARGE_INTEGER start_{};
        UINT message_ = 0;
        WPARAM parameter_ = 0;
        bool removed_ = false, deadline_ = false;
        long long resumeTicks_ = -1;
    public:
        explicit Pump(const Interruption& pause) noexcept {
            if (!span_.log) return;
            QueryPerformanceCounter(&start_);
            if (pause.Matches(span_) && start_.QuadPart >= pause.start) {
                resumeTicks_ = start_.QuadPart - pause.start;
                deadline_ = pause.deadline;
            }
        }
        void Removed(const MSG& message) noexcept {
            if (auto* e = span_.Current()) {
                LARGE_INTEGER end{};
                QueryPerformanceCounter(&end);
                e->Peek(end.QuadPart - start_.QuadPart);
                start_ = end;
                message_ = message.message;
                parameter_ = message.wParam;
                removed_ = true;
            }
        }
        void Finish() noexcept {
            if (auto* e = span_.Current()) {
                LARGE_INTEGER end{};
                QueryPerformanceCounter(&end);
                const auto ticks = end.QuadPart - start_.QuadPart;
                if (removed_) {
                    e->Dispatch(ticks, message_, parameter_);
                    if (resumeTicks_ >= 0) e->Resume(resumeTicks_, deadline_);
                } else e->Peek(ticks);
            }
            span_.log = nullptr;
        }
        ~Pump() { Finish(); }
    };

    void Header(std::FILE* file) const {
        if (entries_.capacity())
            std::fputs(",pre_wait_ticks,pre_gpu_ticks,pre_waits,pre_timers,pre_messages,pre_timeouts,pre_failures,"
                       "last_wait_begin_qpc,last_wait_enter_qpc,last_wait_return_qpc,last_wait_delay_us,last_wait_reason,"
                       "eligibility_ticks,peek_ticks,peak_peek_ticks,dispatch_ticks,peak_dispatch_ticks,dispatched,peak_message,peak_timer", file);
        if (sources_) std::fputs(",pre_viewport_wakes,pre_coordinator_timers,deadline_resumes,limit_resumes,"
                                 "resume_ticks,peak_resume_ticks", file);
        if (arming_) std::fputs(",last_wait_tid,last_wait_arm_begin_qpc,last_wait_arm_end_qpc", file);
    }
    void Write(std::FILE* file, std::size_t i) const {
        if (!entries_.capacity()) return;
        const auto& e = entries_[i];
        std::fprintf(file, ",%lld,%lld,%u,%u,%u,%u,%u,%lld,%lld,%lld,%u,%s,%lld,%lld,%lld,%lld,%lld,%u,%u,%llu",
                     e.waitTicks, e.gpuTicks, e.waits, e.timers, e.messages, e.timeouts, e.failures,
                     e.begin, e.enter, e.returned, e.delayUs, e.reason,
                     e.eligibilityTicks, e.peekTicks, e.peakPeek, e.dispatchTicks, e.peakDispatch, e.dispatched,
                     e.peakMessage, static_cast<unsigned long long>(e.peakTimer));
        if (sources_) std::fprintf(file, ",%u,%u,%u,%u,%lld,%lld", e.viewportWakes, e.coordinatorTimers,
                                   e.deadlineResumes, e.limitResumes, e.resumeTicks, e.peakResume);
        if (arming_) std::fprintf(file, ",%lu,%lld,%lld", e.threadId, e.armBegin, e.armEnd);
    }

private:
    inline static thread_local PlaybackWaitLog* active_ = nullptr;
    std::vector<Entry> entries_;
    Entry pending_{};
    bool sources_ = false, arming_ = false;
};
}
