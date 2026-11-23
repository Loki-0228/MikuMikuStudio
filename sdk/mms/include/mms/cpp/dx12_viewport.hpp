#pragma once

#include <mms/cpp/render.hpp>
#include <cmath>
#include <mms/dx12_viewport.h>

namespace mms::sdk {

enum class Dx12ViewportRecorderSlot { Standard, PriorityPreview };

// Copyable metadata. Resources and the next-sample flag remain borrowed
// through the original viewport frame for the current callback only.
struct Dx12ViewportVideoSample {
    std::uint64_t deviceGeneration = 0;
    std::uint64_t sceneRevision = 0;
    std::uint64_t outputFrame = 0;
    std::uint32_t sampleIndex = 0;
    std::int32_t timelineFrame = 0;
    double timelineSeconds = 0;
    std::uint32_t width = 0, height = 0;
    bool nextSampleRequested = false;
};

class Dx12ViewportVideoServices {
    MmsDx12ViewportApiV1_9 api_{};

    static const MmsDx12ViewportApiV1& Base(const MmsDx12ViewportApiV1_9& api) noexcept {
        return api.viewport.preview.live.project.base;
    }

    static MmsResult VideoFrame(const MmsDx12ViewportFrameV1* frame,
                                const MmsDx12ViewportFrameV1_9*& video) noexcept {
        if (!frame) return MMS_E_ARGUMENT;
        if (frame->h.major != 1 || frame->h.size < sizeof(*frame)) return MMS_E_VERSION;
        if (frame->h.minor < MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR) return MMS_E_UNSUPPORTED;
        if (frame->h.size < sizeof(*video)) return MMS_E_VERSION;
        const auto* candidate = reinterpret_cast<const MmsDx12ViewportFrameV1_9*>(frame);
        const auto& accumulation = candidate->scene.replay.preview.accumulation;
        if (!frame->deviceGeneration || !frame->width || !frame->height || !accumulation.sceneRevision ||
            !accumulation.requestNextFrame || *accumulation.requestNextFrame > 1 ||
            candidate->sampleIndex >= MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES ||
            !std::isfinite(candidate->timelineSeconds)) return MMS_E_ARGUMENT;
        video = candidate;
        return MMS_OK;
    }
public:
    static MmsResult Query(const MmsHostV1& host, Dx12ViewportVideoServices& out) noexcept {
        if (host.h.size < sizeof(host) || host.h.major != 1) return MMS_E_VERSION;
        if (!host.queryService) return MMS_E_ARGUMENT;
        return render_detail::Call([&]() -> MmsResult {
            MmsDx12ViewportApiV1_9 table{};
            const auto result = host.queryService(host.context, render_detail::Text(MMS_DX12_VIEWPORT_SERVICE),
                1, MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR, sizeof(table), &table);
            if (result != MMS_OK) return result;
            auto& base = table.viewport.preview.live.project.base;
            if (base.h.size < sizeof(table) || base.h.major != 1 ||
                base.h.minor < MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR) return MMS_E_VERSION;
            if (!base.setCallbacks || !table.viewport.preview.setPreviewCallbacks || !table.setVideoExportEnabled)
                return MMS_E_UNSUPPORTED;
            base.h = {sizeof(table), 1, MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR};
            out.api_ = table;
            return MMS_OK;
        });
    }

    bool ready() const noexcept { return api_.setVideoExportEnabled != nullptr; }
    const MmsDx12ViewportApiV1_9& api() const noexcept { return api_; }

    // All registration operations run on the host UI thread. Keep the plugin
    // context alive until ClearRecorder succeeds or the host unregisters the plugin.
    // Registration is explicit: while exporting the host can return MMS_E_BUSY.
    MmsResult SetRecorder(Dx12ViewportRecorderSlot slot, MmsDx12ViewportRecordV1 record,
                          MmsDx12ViewportRetireV1 retire, void* user) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        if (bool(record) != bool(retire)) return MMS_E_ARGUMENT;
        auto set = Base(api_).setCallbacks;
        switch (slot) {
        case Dx12ViewportRecorderSlot::Standard: break;
        case Dx12ViewportRecorderSlot::PriorityPreview: set = api_.viewport.preview.setPreviewCallbacks; break;
        default: return MMS_E_ARGUMENT;
        }
        return render_detail::Call([&] { return set(Base(api_).context, record, retire, record ? user : nullptr); });
    }

    MmsResult ClearRecorder(Dx12ViewportRecorderSlot slot) const noexcept {
        return SetRecorder(slot, nullptr, nullptr, nullptr);
    }

    // This setting belongs to the plugin instance. It is independent of the
    // callback slots and applies when this plugin is the active recorder.
    MmsResult SetVideoExportEnabled(bool enabled) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        return render_detail::Call([&] { return api_.setVideoExportEnabled(Base(api_).context, enabled ? 1u : 0u); });
    }

    // Use inside the record callback. A preview frame returns MMS_E_UNSUPPORTED.
    // On failure out keeps its original value.
    static MmsResult ReadSample(const MmsDx12ViewportFrameV1* frame, Dx12ViewportVideoSample& out) noexcept {
        const MmsDx12ViewportFrameV1_9* video = nullptr;
        if (const auto result = VideoFrame(frame, video); result != MMS_OK) return result;
        const auto& accumulation = video->scene.replay.preview.accumulation;
        out = {frame->deviceGeneration, accumulation.sceneRevision, video->outputFrame, video->sampleIndex,
            video->timelineFrame, video->timelineSeconds, frame->width, frame->height, *accumulation.requestNextFrame != 0};
        return MMS_OK;
    }

    // true requests another sample at the same output time. false marks this
    // candidate ready for encoding if recording succeeds. The last permitted
    // sample cannot request another. Failure leaves the request flag unchanged.
    static MmsResult SetNextSampleRequested(const MmsDx12ViewportFrameV1* frame, bool requested) noexcept {
        const MmsDx12ViewportFrameV1_9* video = nullptr;
        if (const auto result = VideoFrame(frame, video); result != MMS_OK) return result;
        if (requested && video->sampleIndex == MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES - 1)
            return MMS_E_ARGUMENT;
        *video->scene.replay.preview.accumulation.requestNextFrame = requested ? 1u : 0u;
        return MMS_OK;
    }
};

} // namespace mms::sdk
