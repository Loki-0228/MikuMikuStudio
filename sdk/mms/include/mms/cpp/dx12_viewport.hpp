#pragma once

#include <mms/cpp/render.hpp>
#include <cmath>
#include <mms/dx12_viewport.h>

namespace mms::sdk {

enum class Dx12ViewportRecorderSlot { Standard, PriorityPreview };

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
    MmsDx12ViewportApiV1 api_{};

    static MmsResult VideoFrame(const MmsDx12ViewportFrameV1* frame) noexcept {
        if (!frame) return MMS_E_ARGUMENT;
        if (frame->h.major != 1 || frame->h.minor != 0 || frame->h.size < sizeof(*frame)) return MMS_E_VERSION;
        if (!frame->isVideoExport) return MMS_E_UNSUPPORTED;
        if (!frame->deviceGeneration || !frame->width || !frame->height || !frame->sceneRevision ||
            !frame->requestNextFrame || *frame->requestNextFrame > 1 ||
            frame->sampleIndex >= MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES ||
            !std::isfinite(frame->timelineSeconds)) return MMS_E_ARGUMENT;
        return MMS_OK;
    }
public:
    static MmsResult Query(const MmsHostV1& host, Dx12ViewportVideoServices& out) noexcept {
        if (host.h.size < sizeof(host) || host.h.major != 1) return MMS_E_VERSION;
        if (!host.queryService) return MMS_E_ARGUMENT;
        return render_detail::Call([&]() -> MmsResult {
            MmsDx12ViewportApiV1 table{};
            const auto result = host.queryService(host.context, render_detail::Text(MMS_DX12_VIEWPORT_SERVICE),
                1, 0, sizeof(table), &table);
            if (result != MMS_OK) return result;
            if (table.h.size < sizeof(table) || table.h.major != 1 || table.h.minor != 0) return MMS_E_VERSION;
            if (!table.setCallbacks || !table.setPreviewCallbacks || !table.setVideoExportEnabled)
                return MMS_E_UNSUPPORTED;
            table.h = {sizeof(table), 1, 0};
            out.api_ = table;
            return MMS_OK;
        });
    }

    bool ready() const noexcept { return api_.setVideoExportEnabled != nullptr; }
    const MmsDx12ViewportApiV1& api() const noexcept { return api_; }

    MmsResult SetRecorder(Dx12ViewportRecorderSlot slot, MmsDx12ViewportRecordV1 record,
                          MmsDx12ViewportRetireV1 retire, void* user) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        if (bool(record) != bool(retire)) return MMS_E_ARGUMENT;
        auto set = api_.setCallbacks;
        switch (slot) {
        case Dx12ViewportRecorderSlot::Standard: break;
        case Dx12ViewportRecorderSlot::PriorityPreview: set = api_.setPreviewCallbacks; break;
        default: return MMS_E_ARGUMENT;
        }
        return render_detail::Call([&] { return set(api_.context, record, retire, record ? user : nullptr); });
    }

    MmsResult ClearRecorder(Dx12ViewportRecorderSlot slot) const noexcept {
        return SetRecorder(slot, nullptr, nullptr, nullptr);
    }

    MmsResult SetVideoExportEnabled(bool enabled) const noexcept {
        if (!ready()) return MMS_E_NOT_READY;
        return render_detail::Call([&] { return api_.setVideoExportEnabled(api_.context, enabled ? 1u : 0u); });
    }

    static MmsResult ReadSample(const MmsDx12ViewportFrameV1* frame, Dx12ViewportVideoSample& out) noexcept {
        if (const auto result = VideoFrame(frame); result != MMS_OK) return result;
        out = {frame->deviceGeneration, frame->sceneRevision, frame->outputFrame, frame->sampleIndex,
            frame->timelineFrame, frame->timelineSeconds, frame->width, frame->height, *frame->requestNextFrame != 0};
        return MMS_OK;
    }

    static MmsResult SetNextSampleRequested(const MmsDx12ViewportFrameV1* frame, bool requested) noexcept {
        if (const auto result = VideoFrame(frame); result != MMS_OK) return result;
        if (requested && frame->sampleIndex == MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES - 1)
            return MMS_E_ARGUMENT;
        *frame->requestNextFrame = requested ? 1u : 0u;
        return MMS_OK;
    }
};

} // namespace mms::sdk
