#pragma once

#include <windows.h>
#include <cstdio>
#include <vector>

namespace mikumikustudio::playback_timing {

struct DispatchProfile {
    HANDLE handle = nullptr;
    unsigned sequence = 0;
    DWORD status = ERROR_NOT_READY;
    DispatchProfile() noexcept {
        HANDLE owned = nullptr;
        status = EnableThreadProfiling(GetCurrentThread(), THREAD_PROFILING_FLAG_DISPATCH, 0, &owned);
        if (!status) handle = owned;
    }
    DispatchProfile(const DispatchProfile&) = delete;
    DispatchProfile& operator=(const DispatchProfile&) = delete;
    ~DispatchProfile() { if (handle) DisableThreadProfiling(handle); }
    DWORD Read(PERFORMANCE_DATA& data) noexcept {
        ++sequence;
        if (status) return status;
        data.Size = sizeof data;
        data.Version = PERFORMANCE_DATA_VERSION;
        return ReadThreadProfilingData(handle, READ_THREAD_PROFILING_FLAG_DISPATCHING, &data);
    }
};
inline DispatchProfile& ThreadProfile() noexcept {
    // An unsuccessful acquisition must never disable a profiler owned
    // by another component. Release our own handle on the same thread.
    static thread_local DispatchProfile profile;
    return profile;
}

// One record per presentation, even when several fixed steps were executed.
// Compare like-for-like intervals: the outer readings bracket the existing
// thread-cycle and QPC stamps. A preemption in the probes widens marginTicks.
class WorldDispatchLog {
public:
    struct Record {
        long long begin = 0, end = 0, marginTicks = 0;
        unsigned long long threadCycles = 0, processCycles = 0, waitReasons = 0;
        unsigned call = 0, switches = 0, profileError = 0;
        bool processValid = false, singleCpu = false;
    };
private:
    Record pending_{};
    std::vector<Record> rows_;
    LARGE_INTEGER outer_{};
    unsigned long long process_ = 0;
    DWORD switches_ = 0, error_ = 0;
    unsigned sequence_ = 0;
    DWORD_PTR affinity_ = 0;
    bool sampleProcess_ = false, processOK_ = false;

    static DWORD_PTR SingleCpuMask() noexcept {
        DWORD_PTR process = 0, system = 0;
        return GetProcessAffinityMask(GetCurrentProcess(), &process, &system) &&
            process && !(process & (process - 1)) ? process : 0;
    }
public:
    // QueryProcessCycleTime can be expensive in a host with many driver
    // threads. Keep it separate from the lightweight switch counter.
    void Enable(std::size_t capacity, bool sampleProcess = false) {
        rows_.reserve(capacity);
        sampleProcess_ = sampleProcess;
    }
    bool Enabled() const noexcept { return rows_.capacity() != 0; }
    void Begin() noexcept {
        auto& profile = ThreadProfile();
        affinity_ = SingleCpuMask();
        PERFORMANCE_DATA data{};
        QueryPerformanceCounter(&outer_);
        error_ = profile.Read(data);
        sequence_ = profile.sequence;
        switches_ = data.ContextSwitchCount;
        processOK_ = sampleProcess_ && QueryProcessCycleTime(GetCurrentProcess(), &process_) != FALSE;
    }
    void End(unsigned call, long long begin, long long end, unsigned long long cycles) noexcept {
        unsigned long long process = 0;
        const bool ok = processOK_ && QueryProcessCycleTime(GetCurrentProcess(), &process) && process >= process_;
        PERFORMANCE_DATA data{};
        const auto error = ThreadProfile().Read(data);
        LARGE_INTEGER last{};
        QueryPerformanceCounter(&last);
        if (end < begin || (pending_.call && end - begin <= pending_.end - pending_.begin)) return;
        auto status = error_ ? error_ : error;
        if (!status && ThreadProfile().sequence != sequence_ + 1) status = ERROR_INVALID_DATA;
        pending_ = {begin, end, begin - outer_.QuadPart + last.QuadPart - end,
                    cycles, ok ? process - process_ : 0, status ? 0 : data.WaitReasonBitMap,
                    call, status ? 0u : unsigned(data.ContextSwitchCount - switches_), status,
                    ok, affinity_ && affinity_ == SingleCpuMask()};
    }
    void Append() {
        if (!Enabled()) return;
        rows_.push_back(pending_);
        pending_ = {};
    }
    const Record& At(std::size_t row) const { return rows_[row]; }
    void Header(std::FILE* file) const {
        if (Enabled()) std::fputs(",longest_world_call,longest_world_begin_qpc,longest_world_end_qpc,"
            "longest_world_margin_ticks,longest_world_thread_cycles,longest_world_process_cycles,"
            "longest_world_process_requested,longest_world_process_valid,longest_world_single_cpu,longest_world_profile_error,"
            "longest_world_switches,longest_world_wait_reasons", file);
    }
    void Write(std::FILE* file, std::size_t index) const {
        if (!Enabled()) return;
        const auto& r = At(index);
        std::fprintf(file, ",%u,%lld,%lld,%lld,%llu,%llu,%u,%u,%u,%u,%u,%llu",
            r.call, r.begin, r.end, r.marginTicks, r.threadCycles, r.processCycles,
            unsigned(sampleProcess_), unsigned(r.processValid), unsigned(r.singleCpu), r.profileError, r.switches, r.waitReasons);
    }
};
} // namespace mikumikustudio::playback_timing
