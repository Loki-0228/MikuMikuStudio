#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/cpp/dx12_viewport.hpp>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <new>
#include <thread>

namespace {
using Microsoft::WRL::ComPtr;
static_assert(offsetof(MmsDx12ViewportFrameV1_9, outputFrame) == sizeof(MmsDx12ViewportFrameV1_8));
static_assert(offsetof(MmsDx12ViewportApiV1_9, setVideoExportEnabled) == sizeof(MmsDx12ViewportApiV1_7));

constexpr uint32_t gpuMarker = 0xca93a569;
MmsString Text(const char* text) { return {text, std::strlen(text)}; }

struct Plugin {
    const MmsHostV1* host = nullptr;
    MmsDx12ViewportApiV1_9 api{};
    mms::sdk::Dx12ViewportVideoServices videoServices;
    bool observer = false;
    wchar_t mode[16]{};
    uint64_t generation = 0, output = 0, revision = 0;
    uint64_t failedGeneration = 0;
    uint32_t sample = 0, width = 0, height = 0;
    double seconds = 0;
    int32_t timeline = 0;
    float matrix[16]{};
    ComPtr<ID3D12Resource> readback;

    bool Mode(const wchar_t* value) const { return std::wcscmp(mode, value) == 0; }
    MmsDx12ViewportApiV1& Base() { return api.viewport.preview.live.project.base; }
    void Log(const char* text) const { host->log(host->context, 1, Text(text)); }
};

bool CopyMarker(Plugin& plugin, const MmsDx12ViewportFrameV1& frame) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = sizeof(gpuMarker);
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> upload;
    if (FAILED(frame.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)))) return false;
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    if (FAILED(frame.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&plugin.readback)))) return false;
    const D3D12_RANGE empty{0, 0};
    void* mapped = nullptr;
    if (FAILED(upload->Map(0, &empty, &mapped))) return false;
    std::memcpy(mapped, &gpuMarker, sizeof(gpuMarker));
    upload->Unmap(0, nullptr);
    if (frame.retain(frame.lifetime, upload.Get()) != MMS_OK) return false;
    frame.commands->CopyBufferRegion(plugin.readback.Get(), 0, upload.Get(), 0, sizeof(gpuMarker));
    return true;
}

MmsResult MMS_CALL Record(void* state, const MmsDx12ViewportFrameV1* frame) {
    auto& plugin = *static_cast<Plugin*>(state);
    if (frame->h.major != 1) return MMS_E_FAILED;
    if (frame->h.minor == MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR)
        return frame->h.size == sizeof(MmsDx12ViewportFrameV1_8) ? MMS_OK : MMS_E_FAILED;
    if (plugin.observer) { plugin.Log("video ABI observer unexpectedly received a video frame"); return MMS_E_FAILED; }
    if (frame->h.minor != MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR || frame->h.size != sizeof(MmsDx12ViewportFrameV1_9) ||
        !frame->deviceGeneration || !frame->device || !frame->commands || !frame->color || !frame->depth ||
        !frame->colorRtv.ptr || !frame->lifetime || !frame->retain) return MMS_E_FAILED;

    const auto& video = *reinterpret_cast<const MmsDx12ViewportFrameV1_9*>(frame);
    const auto& accumulation = video.scene.replay.preview.accumulation;
    mms::sdk::Dx12ViewportVideoSample sample{};
    if (plugin.videoServices.ReadSample(frame, sample) != MMS_OK || sample.nextSampleRequested ||
        sample.outputFrame != video.outputFrame || sample.sampleIndex != video.sampleIndex ||
        sample.sceneRevision != accumulation.sceneRevision || sample.deviceGeneration != frame->deviceGeneration ||
        sample.timelineFrame != video.timelineFrame || sample.timelineSeconds != video.timelineSeconds ||
        sample.width != frame->width || sample.height != frame->height) return MMS_E_FAILED;
    const auto desc = frame->color->GetDesc();
    if (!accumulation.requestNextFrame || *accumulation.requestNextFrame ||
        !std::isfinite(video.timelineSeconds) || frame->width != desc.Width || frame->height != desc.Height ||
        desc.SampleDesc.Count != 1 || !video.scene.readObject ||
        !std::isfinite(video.scene.projection[0]) || !video.scene.projection[0]) return MMS_E_FAILED;

    auto& base = plugin.Base();
    using mms::sdk::Dx12ViewportRecorderSlot;
    if (plugin.videoServices.ClearRecorder(Dx12ViewportRecorderSlot::Standard) != MMS_E_BUSY ||
        plugin.videoServices.ClearRecorder(Dx12ViewportRecorderSlot::PriorityPreview) != MMS_E_BUSY ||
        plugin.api.viewport.setCarrierFilter(base.context, nullptr, nullptr) != MMS_E_BUSY ||
        plugin.videoServices.SetVideoExportEnabled(false) != MMS_E_BUSY) return MMS_E_FAILED;

    if (!plugin.generation) {
        if (video.outputFrame || video.sampleIndex || frame->deviceGeneration == plugin.failedGeneration ||
            !CopyMarker(plugin, *frame)) return MMS_E_FAILED;
        plugin.generation = frame->deviceGeneration;
        plugin.width = frame->width;
        plugin.height = frame->height;
        plugin.Log("video ABI owner mutations blocked");
        if (plugin.failedGeneration) plugin.Log("video ABI retry began on a fresh generation");
    }
    if (plugin.generation != frame->deviceGeneration || plugin.width != frame->width || plugin.height != frame->height)
        return MMS_E_FAILED;
    if (video.sampleIndex == 0) {
        if (video.outputFrame && (video.outputFrame != plugin.output + 1 || video.timelineSeconds <= plugin.seconds ||
                                 accumulation.sceneRevision == plugin.revision)) return MMS_E_FAILED;
        plugin.output = video.outputFrame;
        plugin.sample = 0;
        plugin.revision = accumulation.sceneRevision;
        plugin.seconds = video.timelineSeconds;
        plugin.timeline = video.timelineFrame;
        std::memcpy(plugin.matrix, accumulation.unjitteredWorldViewProjection, sizeof(plugin.matrix));
    } else if (plugin.output != video.outputFrame || ++plugin.sample != video.sampleIndex ||
               plugin.seconds != video.timelineSeconds || plugin.timeline != video.timelineFrame ||
               plugin.revision != accumulation.sceneRevision ||
               std::memcmp(plugin.matrix, accumulation.unjitteredWorldViewProjection, sizeof(plugin.matrix))) {
        return MMS_E_FAILED;
    }

    const bool pending = video.sampleIndex < 2 || plugin.Mode(L"limit");
    const float intermediate[] = {0, 0, 1, 1};
    const float even[] = {0, 1, 0, 1};
    const float odd[] = {1, 0, 0, 1};
    frame->commands->ClearRenderTargetView(frame->colorRtv, pending ? intermediate : (video.outputFrame % 2 ? odd : even), 0, nullptr);
    if (!pending) {
        const D3D12_RECT header{0, 0, static_cast<LONG>(frame->width), static_cast<LONG>(frame->height / 4)};
        const float white[] = {1, 1, 1, 1};
        frame->commands->ClearRenderTargetView(frame->colorRtv, white, 1, &header);
    }
    if (plugin.Mode(L"limit")) *accumulation.requestNextFrame = pending;
    else if (plugin.videoServices.SetNextSampleRequested(frame, pending) != MMS_OK) return MMS_E_FAILED;
    if (video.sampleIndex == 1) {
        if (plugin.Mode(L"fail-retry") && video.outputFrame == 1 && !plugin.failedGeneration) {
            const float discarded[] = {1, 0, 1, 1};
            frame->commands->ClearRenderTargetView(frame->colorRtv, discarded, 0, nullptr);
            if (plugin.videoServices.SetNextSampleRequested(frame, false) != MMS_OK) return MMS_E_FAILED;
            plugin.failedGeneration = frame->deviceGeneration;
            plugin.Log("video ABI rejecting a completed candidate before encoder handoff");
            return MMS_E_FAILED;
        }
        if (plugin.Mode(L"fail") || (plugin.Mode(L"fail-late") && video.outputFrame == 1)) {
            plugin.Log("video ABI returning callback error");
            return MMS_E_FAILED;
        }
        if (plugin.Mode(L"invalid")) { plugin.Log("video ABI returning invalid sample request"); *accumulation.requestNextFrame = 2; }
    }
    return MMS_OK;
}

void MMS_CALL Retire(void* state, uint64_t generation) {
    auto& plugin = *static_cast<Plugin*>(state);
    const bool exportGeneration = generation == plugin.generation;
    char message[128]{};
    std::snprintf(message, sizeof(message), "video ABI %s retired generation=%llu export=%u",
                  plugin.observer ? "observer" : "owner", static_cast<unsigned long long>(generation), unsigned(exportGeneration));
    plugin.Log(message);
    if (!exportGeneration) return;
    const D3D12_RANGE range{0, sizeof(gpuMarker)};
    const D3D12_RANGE empty{0, 0};
    void* mapped = nullptr;
    uint32_t marker = 0;
    if (plugin.readback && SUCCEEDED(plugin.readback->Map(0, &range, &mapped))) {
        std::memcpy(&marker, mapped, sizeof(marker));
        plugin.readback->Unmap(0, &empty);
    }
    plugin.Log(marker == gpuMarker ? "video ABI retained GPU resource completed" : "video ABI GPU copy missing");
    plugin.readback.Reset();
    plugin.generation = 0;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** output) {
    *output = nullptr;
    auto* plugin = new (std::nothrow) Plugin;
    if (!plugin) return MMS_E_MEMORY;
    plugin->host = host;
    *output = plugin;
    return MMS_OK;
}

MmsResult MMS_CALL Start(void* state) {
    auto& plugin = *static_cast<Plugin*>(state);
#ifdef MMS_DX12_VIDEO_PROBE_OBSERVER
    plugin.observer = true;
#endif
    GetEnvironmentVariableW(L"MMS_TEST_DX12_VIDEO_MODE", plugin.mode, ARRAYSIZE(plugin.mode));
    const auto& host = *plugin.host;
    const auto service = Text(MMS_DX12_VIEWPORT_SERVICE);
    unsigned char unchanged[sizeof(plugin.api)]{};
    unsigned char rejected[sizeof(plugin.api)]{};
    struct Previous {
        MmsDx12ViewportApiV1_7 api{};
        uint64_t canary = 0x33f02ac1;
    } previous;
    const auto query = [&](uint32_t major, uint32_t minor, uint32_t bytes, void* value) {
        return host.queryService(host.context, service, major, minor, bytes, value);
    };
    if (query(2, 0, sizeof(rejected), rejected) != MMS_E_VERSION ||
        query(1, UINT32_MAX, sizeof(rejected), rejected) != MMS_E_VERSION ||
        query(1, 9, sizeof(rejected) - 1, rejected) != MMS_E_ARGUMENT ||
        std::memcmp(rejected, unchanged, sizeof(rejected)) ||
        query(1, 8, sizeof(previous.api), &previous.api) != MMS_OK ||
        previous.api.preview.live.project.base.h.minor != 8 || previous.canary != 0x33f02ac1 ||
        query(1, 9, sizeof(plugin.api), &plugin.api) != MMS_OK) return MMS_E_FAILED;
    auto& base = plugin.Base();
    if (base.h.major != 1 || base.h.minor != 9 || base.h.size != sizeof(plugin.api) ||
        plugin.api.setVideoExportEnabled(base.context, 2) != MMS_E_ARGUMENT ||
        mms::sdk::Dx12ViewportVideoServices::Query(host, plugin.videoServices) != MMS_OK) return MMS_E_FAILED;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = plugin.videoServices.SetVideoExportEnabled(true); });
    worker.join();
    if (workerResult != MMS_E_THREAD) return MMS_E_FAILED;
    const auto optIn = plugin.videoServices.SetVideoExportEnabled(true);
    if (optIn != MMS_OK) return optIn;
    if (plugin.Mode(L"optout") && plugin.videoServices.SetVideoExportEnabled(false) != MMS_OK) return MMS_E_FAILED;
    using mms::sdk::Dx12ViewportRecorderSlot;
    const auto slot = plugin.observer ? Dx12ViewportRecorderSlot::Standard : Dx12ViewportRecorderSlot::PriorityPreview;
    const auto result = plugin.videoServices.SetRecorder(slot, Record, Retire, &plugin);
    if (result == MMS_OK) plugin.Log(plugin.observer ? "video ABI observer started" : "video ABI owner started");
    return result;
}

MmsResult MMS_CALL Stop(void* state) {
    const auto& plugin = *static_cast<Plugin*>(state);
    plugin.Log(plugin.observer ? "video ABI observer stopped" : "video ABI owner stopped");
    return plugin.generation ? MMS_E_BUSY : MMS_OK;
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
void MMS_CALL Destroy(void* state) { delete static_cast<Plugin*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
