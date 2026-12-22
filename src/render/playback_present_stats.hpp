#pragma once

#include <windows.h>
#include <dxgi.h>
#include <cstdio>
#include <vector>

namespace mikumikustudio::frame_rate::audit {

// A display statistic can lag submission, including on hardware flip queues.
// Keep both status codes and the sampling interval. Never flush the compositor.
class PresentStatsLog {
public:
    struct Sample {
        LARGE_INTEGER begin{}, end{};
        HRESULT countResult = E_PENDING, statsResult = E_PENDING;
        UINT submitted = 0, displayed = 0, refresh = 0;
    };
    struct Entry {
        UINT64 serial = 0, generation = 0;
        Sample before, after;
    };

    void Enable(std::size_t capacity) { rows_.reserve(capacity); }
    bool Enabled() const noexcept { return rows_.capacity() != 0; }

    template<class Chain>
    void Before(Chain* swap, UINT64 serial, UINT64 generation) noexcept {
        if (rows_.size() == rows_.capacity()) return;
        pending_ = {serial, generation};
        Read(swap, pending_.before);
    }

    template<class Chain>
    void After(Chain* swap, UINT64 serial) noexcept {
        if (serial && pending_.serial == serial) Read(swap, pending_.after);
    }

    void Append(UINT64 serial) {
        if (rows_.size() == rows_.capacity()) return;
        // A rejected attempt or a fallback must not leak into the next row.
        rows_.push_back(serial && pending_.serial == serial ? pending_ : Entry{});
        pending_ = {};
    }

    const Entry& operator[](std::size_t i) const { return rows_[i]; }
    void Header(std::FILE* file) const {
        if (!Enabled()) return;
        std::fputs(",dxgi_generation", file);
        for (const char* side : {"before", "after"})
            for (const char* field : {"begin_qpc", "end_qpc", "count_hr", "submitted", "stats_hr", "displayed", "refresh"})
                std::fprintf(file, ",dxgi_%s_%s", side, field);
    }
    void Write(std::FILE* file, std::size_t i) const {
        if (!Enabled()) return;
        const auto& row = rows_[i];
        std::fprintf(file, ",%llu", row.generation);
        for (const auto* s : {&row.before, &row.after})
            std::fprintf(file, ",%lld,%lld,%ld,%u,%ld,%u,%u", s->begin.QuadPart, s->end.QuadPart,
                         s->countResult, s->submitted, s->statsResult, s->displayed, s->refresh);
    }

private:
    template<class Chain>
    static void Read(Chain* swap, Sample& s) noexcept {
        DXGI_FRAME_STATISTICS stats{};
        UINT count = 0;
        QueryPerformanceCounter(&s.begin);
        s.countResult = swap->GetLastPresentCount(&count);
        s.statsResult = swap->GetFrameStatistics(&stats);
        QueryPerformanceCounter(&s.end);
        if (s.countResult == S_OK) s.submitted = count;
        if (s.statsResult == S_OK) {
            s.displayed = stats.PresentCount;
            s.refresh = stats.PresentRefreshCount;
        }
    }

    std::vector<Entry> rows_;
    Entry pending_;
};

}
