#pragma once

#include "playback_world_dispatch.hpp"
#include <array>
#include <cstdio>
#include <vector>

namespace mikumikustudio::frame_rate::audit {

// Profile just the UI thread. The wait bitmap is consumed by a read, whereas
// switches and cycles are cumulative. Never report an interrupted pair.
class PlaybackDispatchLog {
public:
    enum Part { Wait, Scene, Geometry, Shadow, Present, Carriers, Count };
    enum Piece { Indices, Bindings, Deformers, Restore, Sort, Finalize, PieceCount };
    struct Sample {
        long long begin = 0, end = 0, margin = 0;
        unsigned long long cycles = 0, reasons = 0;
        DWORD switches = 0, error = ERROR_NO_DATA;
    };
    // Keep the five ordinary phases at their original size and CSV offsets.
    using Row = std::array<Sample, Carriers>;

    using Pieces = std::array<Sample, PieceCount>;
    struct Detail {
        Pieces pieces;
        Sample carriers;
    };
    void Enable(std::size_t capacity, bool detailed = false) {
        rows_.reserve(capacity);
        if (detailed) details_.reserve(rows_.capacity());
    }
    bool Detailed() const noexcept { return details_.capacity() && Enabled(); }
    const Pieces& GeometryAt(std::size_t index) const noexcept { return details_[index].pieces; }
    const Sample& CarriersAt(std::size_t index) const noexcept { return details_[index].carriers; }
    bool Enabled() const noexcept { return rows_.size() < rows_.capacity(); }
    const Row& operator[](std::size_t index) const noexcept { return rows_[index]; }

    void ResetFrom(Part first) noexcept {
        if (!Enabled()) return;
        Cancel();
        for (unsigned i = first; i < Carriers; ++i) pending_[i] = {};
        // Carrier lookup belongs to the native attempt, before geometry.
        if (first <= Geometry && Detailed()) detail_ = {};
    }

    void Begin(Part part) noexcept {
        if (!Enabled() || (part == Carriers && !Detailed())) return;
        Cancel();
        active_ = part;
        if (part == Geometry && Detailed()) {
            detail_.pieces = {};
            piece_ = Indices;
        }
        auto& s = Pending(part);
        s = {};
        auto& profile = playback_timing::ThreadProfile();
        PERFORMANCE_DATA data{};
        s.begin = Now();
        s.error = profile.Read(data);
        s.margin = Now() - s.begin;
        s.cycles = data.CycleTime;
        s.switches = data.ContextSwitchCount;
        sequence_ = profile.sequence;
    }

    void End(Part part) noexcept { Complete(part, PieceCount); }

    // A read consumes the reason bitmap. Use it both to finish the current
    // piece and to seed the next one, with no unobserved interval in between.
    void Next(Piece next) noexcept {
        if (active_ != Geometry || !Detailed()) return;
        if (next <= piece_ || next >= PieceCount) { Cancel(); return; }
        Complete(Geometry, next);
    }
private:
    Sample& Pending(Part part) noexcept {
        return part == Carriers ? detail_.carriers : pending_[part];
    }
    void Complete(Part part, Piece next) noexcept {
        if (active_ != part) return;
        auto& s = Pending(part);
        auto& profile = playback_timing::ThreadProfile();
        PERFORMANCE_DATA data{};
        const auto last = Now();
        const auto error = profile.Read(data);
        s.end = Now();
        s.margin += s.end - last;
        if (!s.error) s.error = error;
        if (!s.error && (profile.sequence != sequence_ + 1 || data.CycleTime < s.cycles))
            s.error = ERROR_INVALID_DATA;
        if (s.error) {
            s.cycles = s.switches = 0;
        } else {
            s.cycles = data.CycleTime - s.cycles;
            s.switches = data.ContextSwitchCount - s.switches;
            s.reasons = data.WaitReasonBitMap;
        }
        if (part == Geometry && Detailed()) {
            detail_.pieces[piece_] = s;
            if (next != PieceCount) {
                piece_ = next;
                const auto elapsed = s.end - last;
                s = {last, 0, elapsed, data.CycleTime, 0, data.ContextSwitchCount, error};
                sequence_ = profile.sequence;
                return;
            }
            // Shared read windows overlap. Charge each read once in the
            // parent and preserve any failure until the next render attempt.
            s = detail_.pieces[Indices];
            for (unsigned i = Indices + 1; i < PieceCount; ++i) {
                const auto& piece = detail_.pieces[i];
                if (!piece.begin) continue;
                s.margin += piece.margin - (s.end - piece.begin);
                s.end = piece.end;
                s.cycles += piece.cycles;
                s.switches += piece.switches;
                s.reasons |= piece.reasons;
                if (!s.error) s.error = piece.error;
            }
            if (s.error) s.cycles = s.switches = s.reasons = 0;
        }
        active_ = Count;
    }

public:
    void Append(bool nativePresented = true) noexcept {
        if (!Enabled()) return;
        if (!nativePresented) ResetFrom(Geometry);
        Cancel();
        if (Detailed()) {
            details_.push_back(detail_);
            detail_ = {};
        }
        rows_.push_back(pending_);
        pending_ = {};
    }
    void Header(std::FILE* file) const {
        if (!rows_.capacity()) return;
        const auto fields = [file](const char* part) {
            for (auto field : {"begin_qpc", "end_qpc", "margin_ticks", "cycles", "switches", "reasons", "error"})
                std::fprintf(file, ",dispatch_%s_%s", part, field);
        };
        for (auto part : names) fields(part);
        if (details_.capacity()) {
            for (auto part : pieceNames) fields(part);
            fields("carriers");
        }
    }
    void Write(std::FILE* file, std::size_t index) const {
        if (!rows_.capacity()) return;
        const auto write = [file](const Sample& s) {
            std::fprintf(file, ",%lld,%lld,%lld,%llu,%lu,%llu,%lu",
                         s.begin, s.end, s.margin, s.cycles, s.switches, s.reasons, s.error);
        };
        for (const auto& s : rows_[index]) write(s);
        if (details_.capacity()) {
            for (const auto& s : GeometryAt(index)) write(s);
            write(CarriersAt(index));
        }
    }
private:
    void Cancel() noexcept {
        if (active_ == Geometry && Detailed()) detail_.pieces = {};
        if (active_ != Count) Pending(active_) = {};
        active_ = Count;
    }
    static long long Now() noexcept {
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        return qpc.QuadPart;
    }
    inline static constexpr const char* names[] = {"wait", "scene", "geometry", "shadow", "present"};
    static_assert(std::size(names) == Carriers);
    inline static constexpr const char* pieceNames[] = {
        "geo_indices", "geo_bindings", "geo_deformers", "geo_restore", "geo_sort", "geo_finalize"
    };
    static_assert(std::size(pieceNames) == PieceCount);
    std::vector<Detail> details_;
    Detail detail_{};
    Piece piece_ = Indices;
    std::vector<Row> rows_;
    Row pending_{};
    Part active_ = Count;
    unsigned sequence_ = 0;
};
}
