#pragma once

#include <Windows.h>
#include <array>
#include <cstdio>
#include <vector>

namespace mikumikustudio::frame_rate::audit {

// The ordinary audit keeps its original row size and CSV layout. An optional
// parallel log records only the final attempt plus totals for earlier retries.
struct NativeStages {
    struct Stamp {
        LARGE_INTEGER qpc{};
        unsigned long long cycles = 0;
        void Mark() noexcept {
            QueryThreadCycleTime(GetCurrentThread(), &cycles);
            QueryPerformanceCounter(&qpc);
        }
    };
    enum Point {
        Drained, Setup, Samplers, Objects, Carriers, Indices, Described, Prepared,
        Resized, BeforeIndex, Slot, Ready, Reset, Gathered, Skinned, Queue,
        Executed, Retained, Signaled, Visible, Count
    };
    std::array<Stamp, Count> stamps{};
    void Mark(Point point) noexcept { stamps[point].Mark(); }
};

class NativeStageLog {
public:
    struct Entry {
        NativeStages stages;
        long long deferredTicks = 0, rejectedTicks = 0;
        unsigned deferred = 0, rejected = 0;
    };
    // Modes 3 and 4 record the fourteen boundaries between Skinned and Queue.
    inline static constexpr const char* commands[] = {
        "geometry", "shadow", "targets", "layers", "preprocess", "projected", "opaque",
        "transparent", "edges", "resolve", "finish", "viewport_depth", "viewport", "post"
    };
    using CommandStamps = std::array<NativeStages::Stamp, std::size(commands)>;
    // CPU mode 2 records slot reuse independently of GPU timing.
    struct Recycle {
        enum Point { Uploaded, Published, Cleared, Mesh, Allocator, Readback, Timing, Gather, Count };
        std::array<NativeStages::Stamp, Count> stamps{};
        UINT64 previousSerial = 0;
        UINT64 indexBytes = 0, indexUploadBytes = 0, indexCopyBytes = 0;
        unsigned reusedBones = 0, packedBones = 0;
        long long modelInputTicks = 0;
        NativeStages::Stamp indexSources{};
        UINT64 topologyRevision = 0, modelIndexBytes = 0, skippedIndexBytes = 0;
        unsigned slot = 0, uploads = 0, retained = 0, pipelines = 0, mipPages = 0, mipViews = 0;
        void Mark(Point point) noexcept { stamps[point].Mark(); }
    };
    void Enable(std::size_t capacity, bool scene = false, bool recycle = false) {
        entries_.reserve(capacity);
        if (scene) commands_.reserve(entries_.capacity());
        if (recycle) recycle_.reserve(entries_.capacity());
    }
    CommandStamps* PendingCommands() noexcept {
        return commands_.capacity() && entries_.size() < entries_.capacity() ? &pendingCommands_ : nullptr;
    }
    const CommandStamps* CommandsAt(std::size_t index) const noexcept {
        return index < commands_.size() ? &commands_[index] : nullptr;
    }
    Recycle* PendingRecycle() noexcept {
        return recycle_.capacity() && entries_.size() < entries_.capacity() ? &pendingRecycle_ : nullptr;
    }
    const Recycle* RecycleAt(std::size_t index) const noexcept {
        return index < recycle_.size() ? &recycle_[index] : nullptr;
    }
    bool Enabled() const noexcept { return entries_.capacity() != 0; }
    NativeStages* Begin() noexcept {
        if (entries_.size() == entries_.capacity()) return nullptr;
        pending_.stages = {};
        if (commands_.capacity()) pendingCommands_ = {};
        if (recycle_.capacity()) pendingRecycle_ = {};
        return &pending_.stages;
    }
    void Retry(bool rejected, LARGE_INTEGER start, LARGE_INTEGER end) noexcept {
        if (!Enabled() || start.QuadPart <= 0 || end.QuadPart < start.QuadPart) return;
        ++(rejected ? pending_.rejected : pending_.deferred);
        (rejected ? pending_.rejectedTicks : pending_.deferredTicks) += end.QuadPart - start.QuadPart;
    }
    void Append(bool presented) noexcept {
        if (entries_.size() == entries_.capacity()) return;
        if (!presented) pending_.stages = {};
        entries_.push_back(pending_);
        if (commands_.capacity()) {
            if (!presented) pendingCommands_ = {};
            commands_.push_back(pendingCommands_);
            pendingCommands_ = {};
        }
        if (recycle_.capacity()) {
            if (!presented) pendingRecycle_ = {};
            recycle_.push_back(pendingRecycle_);
            pendingRecycle_ = {};
        }
        pending_ = {};
    }
    const Entry& operator[](std::size_t index) const noexcept { return entries_[index]; }

    void Header(std::FILE* file) const {
        if (!Enabled()) return;
        constexpr const char* names[] = {
            "drained", "setup", "samplers", "objects", "carriers", "indices", "described", "prepared",
            "resized", "before_index", "slot", "ready", "reset", "gathered", "skinned", "queue",
            "executed", "retained", "signaled", "visible"
        };
        static_assert(sizeof(names) / sizeof(*names) == NativeStages::Count);
        for (const auto* name : names) std::fprintf(file, ",native_%s_qpc,native_%s_cycles", name, name);
        if (commands_.capacity())
            for (const auto* name : commands) std::fprintf(file, ",native_%s_qpc,native_%s_cycles", name, name);
        std::fputs(",native_deferred,native_deferred_ticks,native_rejected,native_rejected_ticks", file);
        if (recycle_.capacity()) {
            std::fputs(",native_recycle_slot,native_recycle_previous_serial,native_recycle_uploads,"
                       "native_recycle_retained,native_recycle_pipelines,native_recycle_mip_pages,native_recycle_mip_views", file);
            constexpr const char* points[] = {
                "uploaded", "published", "cleared", "mesh", "allocator", "readback", "timing", "gather"
            };
            static_assert(std::size(points) == Recycle::Count);
            for (const auto* name : points)
                std::fprintf(file, ",native_recycle_%s_qpc,native_recycle_%s_cycles", name, name);
            std::fputs(",native_index_bytes,native_index_upload_bytes,native_index_copy_bytes", file);
            std::fputs(",native_bone_reused,native_bone_packed,native_model_input_ticks", file);
            std::fputs(",native_index_sources_qpc,native_index_sources_cycles,native_topology_revision,native_model_index_bytes,native_index_skipped_bytes", file);
        }
    }
    void Write(std::FILE* file, std::size_t index) const {
        if (!Enabled()) return;
        const auto& row = entries_[index];
        for (const auto& stamp : row.stages.stamps)
            std::fprintf(file, ",%lld,%llu", stamp.qpc.QuadPart, stamp.cycles);
        if (const auto* points = CommandsAt(index))
            for (const auto& stamp : *points) std::fprintf(file, ",%lld,%llu", stamp.qpc.QuadPart, stamp.cycles);
        std::fprintf(file, ",%u,%lld,%u,%lld", row.deferred, row.deferredTicks, row.rejected, row.rejectedTicks);
        if (const auto* slot = RecycleAt(index)) {
            std::fprintf(file, ",%u,%llu,%u,%u,%u,%u,%u", slot->slot, slot->previousSerial, slot->uploads,
                         slot->retained, slot->pipelines, slot->mipPages, slot->mipViews);
            for (const auto& stamp : slot->stamps)
                std::fprintf(file, ",%lld,%llu", stamp.qpc.QuadPart, stamp.cycles);
            std::fprintf(file, ",%llu,%llu,%llu", slot->indexBytes, slot->indexUploadBytes, slot->indexCopyBytes);
            std::fprintf(file, ",%u,%u,%lld", slot->reusedBones, slot->packedBones, slot->modelInputTicks);
            std::fprintf(file, ",%lld,%llu,%llu,%llu,%llu", slot->indexSources.qpc.QuadPart, slot->indexSources.cycles,
                         slot->topologyRevision, slot->modelIndexBytes, slot->skippedIndexBytes);
        }
    }
private:
    std::vector<Entry> entries_;
    std::vector<CommandStamps> commands_;
    std::vector<Recycle> recycle_;
    CommandStamps pendingCommands_{};
    Recycle pendingRecycle_{};
    Entry pending_;
};

} // namespace mikumikustudio::frame_rate::audit
