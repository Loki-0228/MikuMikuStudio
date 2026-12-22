#pragma once

#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

namespace mikumikustudio::frame_rate::audit {

// Additional storage is reserved only for an explicitly requested clock trace.
// The queue is calibrated after Present and its fence samples, never between them.
class GpuClockLog {
public:
    struct GeometryReadback {
        UINT64 start = 0, end = 0;
        LONGLONG waitTicks = 0; // CPU QPC, independent of the GPU timestamps.
        bool Valid(UINT64 skinEnd, UINT64 drawStart) const noexcept {
            if (!start) return !end && !waitTicks;
            return skinEnd && skinEnd <= start && start <= end && end <= drawStart && waitTicks >= 0;
        }
    };
    struct Entry {
        UINT64 serial = 0, generation = 0, frequency = 0;
        UINT64 skinStart = 0, skinEnd = 0, drawStart = 0, drawEnd = 0;
        UINT64 gpu = 0, cpu = 0;
        LARGE_INTEGER begin{}, end{};
        HRESULT result = S_FALSE;
        bool attempted = false;
        GeometryReadback readback{};
    };

    // Modes 3 and 4 share the scene markers. Mode 4 separately times the
    // main skin dispatch inside the existing skin interval.
    static constexpr unsigned sceneStampCount = 18;
    static constexpr unsigned viewportDepthStamp = sceneStampCount - 4;
    struct Scene {
        std::array<UINT64, sceneStampCount - 4> ticks{};
        UINT64 viewportDepth = 0;
        unsigned samples = 0, projectedCopies = 0;
        bool layers = false, srgbCopy = false;
    };
    struct Skin {
        UINT64 prepare = 0, dispatch = 0, finish = 0;
    };
    enum class Calibration { Enabled, Disabled };
    void Enable(std::size_t capacity, bool scene = false, bool skin = false,
                Calibration calibration = Calibration::Enabled) {
        calibration_ = calibration;
        entries_.reserve(capacity);
        if (scene || skin) scenes_.reserve(entries_.capacity());
        if (skin) skins_.reserve(entries_.capacity());
    }
    const Scene* SceneAt(std::size_t index) const noexcept {
        return index < scenes_.size() && scenes_[index].samples ? &scenes_[index] : nullptr;
    }
    const Skin* SkinAt(std::size_t index) const noexcept {
        return index < skins_.size() && SceneAt(index) ? &skins_[index] : nullptr;
    }
    bool Enabled() const noexcept { return entries_.capacity() != 0; }
    const Entry& operator[](std::size_t index) const noexcept { return entries_[index]; }

    template<class Calibrate>
    void Presented(UINT64 serial, UINT64 generation, UINT64 frequency, LONGLONG now,
                   LONGLONG qpcFrequency, Calibrate calibrate) noexcept {
        if (!Enabled() || !serial || !generation || !frequency || now <= 0 || qpcFrequency <= 0) return;
        pending_ = {serial, generation, frequency};
        // A relative-only trace keeps the same markers, readbacks and CSV
        // columns, without sampling the queue's CPU/GPU clock pair.
        if (calibration_ == Calibration::Disabled) return;
        if (generation == generation_ && frequency == frequency_ && now >= last_ &&
            now - last_ < qpcFrequency / 4) return;

        // Limit failed calls too. Calibration failure does not invalidate
        // relative GPU durations or change how the preview is presented.
        generation_ = generation;
        frequency_ = frequency;
        last_ = now;
        pending_.attempted = true;
        QueryPerformanceCounter(&pending_.begin);
        pending_.result = calibrate(&pending_.gpu, &pending_.cpu);
        QueryPerformanceCounter(&pending_.end);
    }

    void Append(UINT64 serial) noexcept {
        if (entries_.size() == entries_.capacity()) return;
        entries_.push_back(serial && pending_.serial == serial ? pending_ : Entry{});
        if (scenes_.capacity()) scenes_.emplace_back();
        if (skins_.capacity()) skins_.emplace_back();
        pending_ = {};
    }

    void Publish(std::size_t index, UINT64 serial, UINT64 generation, UINT64 skinStart,
                 UINT64 skinEnd, UINT64 drawStart, UINT64 drawEnd,
                 const GeometryReadback* readback = nullptr) noexcept {
        if (index >= entries_.size() || !serial || !drawStart || drawStart > drawEnd ||
            skinStart > skinEnd || skinEnd > drawStart || (!skinStart != !skinEnd)) return;
        if (readback && !readback->Valid(skinEnd, drawStart)) return;
        auto& e = entries_[index];
        if (e.serial != serial || e.generation != generation) return;
        e.skinStart = skinStart;
        e.skinEnd = skinEnd;
        e.drawStart = drawStart;
        e.drawEnd = drawEnd;
        e.readback = readback ? *readback : GeometryReadback{};
    }
    void PublishScene(std::size_t index, UINT64 serial, UINT64 generation,
                      const UINT64 (&stamps)[sceneStampCount], unsigned samples,
                      unsigned projectedCopies, bool layers, bool srgbCopy,
                      const UINT64* dispatch = nullptr) noexcept {
        if (index >= scenes_.size()) return;
        const auto& e = entries_[index];
        if (!e.drawStart || e.serial != serial || e.generation != generation ||
            e.drawStart != stamps[2] || e.drawEnd != stamps[sceneStampCount - 1] ||
            !std::is_sorted(stamps + 2, stamps + sceneStampCount)) return;
        if (skins_.capacity()) {
            // Empty geometry resolves only draw queries. Never inspect the
            // unwritten skin slots or reuse a previous frame's dispatch pair.
            if (e.skinStart) {
                if (!dispatch || e.skinStart != stamps[0] || e.skinEnd != stamps[1] ||
                    dispatch[0] < e.skinStart || dispatch[0] > dispatch[1] || dispatch[1] > e.skinEnd) return;
                skins_[index] = {dispatch[0] - e.skinStart, dispatch[1] - dispatch[0], e.skinEnd - dispatch[1]};
            } else if (dispatch) return;
        }
        auto& row = scenes_[index];
        row.viewportDepth = stamps[viewportDepthStamp] - stamps[viewportDepthStamp - 1];
        unsigned previous = 2, next = 0;
        for (unsigned i = 3; i < sceneStampCount; ++i) {
            if (i == viewportDepthStamp) continue;
            row.ticks[next++] = stamps[i] - stamps[previous];
            previous = i;
        }
        // Draw markers still describe the submission that ends in Present.
        // Include the separate geometry list without charging the idle gap.
        row.ticks.front() += e.readback.end - e.readback.start;
        row.samples = samples;
        row.projectedCopies = projectedCopies;
        row.layers = layers;
        row.srgbCopy = srgbCopy;
    }
    void SceneHeader(std::FILE* file) const {
        if (!scenes_.capacity()) return;
        constexpr const char* names[] = {"geometry", "shadow", "targets", "layers", "preprocess", "projected",
            "opaque", "transparent", "edges", "resolve", "finish", "viewport", "post", "hud"};
        static_assert(std::size(names) == sceneStampCount - 4);
        std::fputs(",gpu_samples,gpu_projected_copies,gpu_layer_list,gpu_srgb_copy", file);
        for (const auto* name : names) std::fprintf(file, ",gpu_%s_ms", name);
        std::fputs(",gpu_viewport_depth_ms", file);
        if (skins_.capacity())
            std::fputs(",gpu_skin_prepare_ms,gpu_skin_dispatch_ms,gpu_skin_finish_ms", file);
    }
    void WriteScene(std::FILE* file, std::size_t index) const {
        if (!scenes_.capacity()) return;
        const auto& row = scenes_[index];
        std::fprintf(file, ",%u,%u,%u,%u", row.samples, row.projectedCopies, unsigned(row.layers), unsigned(row.srgbCopy));
        const double scale = row.samples ? 1000.0 / entries_[index].frequency : 0.0;
        for (const auto ticks : row.ticks) std::fprintf(file, ",%.6f", ticks * scale);
        std::fprintf(file, ",%.6f", row.viewportDepth * scale);
        if (skins_.capacity()) {
            const auto& skin = skins_[index];
            std::fprintf(file, ",%.6f,%.6f,%.6f", skin.prepare * scale, skin.dispatch * scale, skin.finish * scale);
        }
    }
private:
    std::vector<Scene> scenes_;
    std::vector<Skin> skins_;
    std::vector<Entry> entries_;
    Entry pending_;
    Calibration calibration_ = Calibration::Enabled;
    UINT64 generation_ = 0, frequency_ = 0;
    LONGLONG last_ = 0;
};

} // namespace mikumikustudio::frame_rate::audit
