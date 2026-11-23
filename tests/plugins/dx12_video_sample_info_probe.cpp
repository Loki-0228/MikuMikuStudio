#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/dx12_viewport.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <new>
#include <thread>

static_assert(offsetof(MmsDx12ViewportApiV1_21, readVideoSampleInfo) == sizeof(MmsDx12ViewportApiV1_20));
static_assert(sizeof(MmsDx12VideoSampleInfoV1) == 32);
static_assert(offsetof(MmsDx12ViewportApiV1_24, setVideoExportModes) == sizeof(MmsDx12ViewportApiV1_23));
static_assert(offsetof(MmsDx12ViewportApiV1_25, getVideoExportModes) == sizeof(MmsDx12ViewportApiV1_24));

namespace {
MmsString Text(const char* value) { return {value, std::strlen(value)}; }

bool Same(const MmsDx12VideoSampleInfoV1& a, const MmsDx12VideoSampleInfoV1& b) {
    return a.sceneRevision == b.sceneRevision && a.outputFrame == b.outputFrame && a.sampleIndex == b.sampleIndex &&
        a.timelineFrame == b.timelineFrame && a.timelineSeconds == b.timelineSeconds;
}

enum class Interruption { None, CallbackError, Cancel, DeviceRemoval };
constexpr uint32_t SequenceModes = MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA |
    MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE;
constexpr uint32_t StillModes = MMS_DX12_VIDEO_EXPORT_STILL_ALPHA | MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE;
constexpr uint32_t VideoModes = MMS_DX12_VIDEO_EXPORT_ALPHA | MMS_DX12_VIDEO_EXPORT_OPAQUE;
constexpr uint32_t AlphaModes = MMS_DX12_VIDEO_EXPORT_ALPHA | MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA |
    MMS_DX12_VIDEO_EXPORT_STILL_ALPHA;

struct Probe {
    const MmsHostV1* host;
    MmsDx12ViewportApiV1_21 api;
    MmsDx12VideoSampleInfoV1 early{};
    MmsDx12VideoSampleInfoV1 prepared{};
    uint64_t generation = 0;
    uint64_t interruptedGeneration = 0;
    uint64_t removedGeneration = 0;
    Microsoft::WRL::ComPtr<ID3D12Device5> removedDevice;
    unsigned previewSamples = 0;
    bool removePreview = false, recoveredPreview = false;
    Interruption interruption = Interruption::None;
    bool pending = false;
    bool expectEarly = false, earlyPending = false;
    bool preview[3]{};
    decltype(MmsDx12ViewportApiV1_24::setVideoExportModes) setModes = nullptr;
    decltype(MmsDx12ViewportApiV1_24::readVideoExportMode) readMode = nullptr;
    uint32_t earlyMode = 0, exportMode = 0;

    explicit Probe(const MmsHostV1* value) : host(value) { std::memset(&api, 0, sizeof(api)); }
    const MmsDx12ViewportApiV1_10& PreprocessApi() const {
        return api.assignments.assets.postprocess.carriers.outputs.offscreen.state.styles.targets.timing.preprocess;
    }
    const MmsDx12ViewportApiV1& Base() const { return PreprocessApi().preview.viewport.preview.live.project.base; }
    void Log(const char* text) const { host->log(host->context, 1, Text(text)); }
    void LogGeneration(const char* action) const {
        char line[96]{};
        std::snprintf(line, sizeof(line), "video sample info export %s generation=%llu", action,
            static_cast<unsigned long long>(generation));
        Log(line);
    }
    MmsResult Read(const MmsDx12ViewportFrameV1* frame, MmsDx12VideoSampleInfoV1& info) const {
        return api.readVideoSampleInfo(Base().context, frame, &info);
    }
    MmsResult Preview(const MmsDx12ViewportFrameV1& frame, unsigned phase) {
        const MmsDx12VideoSampleInfoV1 marker{33, 34, 35, -36, 37};
        auto info = marker;
        if (Read(&frame, info) != MMS_E_NOT_FOUND || !Same(info, marker)) return MMS_E_FAILED;
        uint32_t mode = UINT32_MAX;
        if (readMode && (readMode(Base().context, &frame, &mode) != MMS_E_NOT_FOUND || mode != UINT32_MAX))
            return MMS_E_FAILED;
        constexpr const char* phaseNames[]{"video sample info preview prepare", "video sample info preview preprocess",
            "video sample info preview record"};
        if (!preview[phase]) Log(phaseNames[phase]);
        preview[phase] = true;
        return MMS_OK;
    }
    bool ReadMode(const MmsDx12ViewportFrameV1& frame, uint32_t& mode) const {
        mode = MMS_DX12_VIDEO_EXPORT_OPAQUE;
        return !readMode || (readMode(Base().context, &frame, &mode) == MMS_OK &&
            (mode & (VideoModes | SequenceModes | StillModes)) && !(mode & (mode - 1)));
    }
    MmsResult RemoveDevice(const MmsDx12ViewportFrameV1& frame) {
        if (removedDevice || !frame.device || FAILED(frame.device->QueryInterface(IID_PPV_ARGS(&removedDevice))))
            return MMS_E_UNSUPPORTED;
        removedGeneration = frame.deviceGeneration;
        removedDevice->RemoveDevice();
        const auto reason = removedDevice->GetDeviceRemovedReason();
        char line[112]{};
        std::snprintf(line, sizeof(line), "video sample info removed device generation=%llu reason=0x%08lx",
            static_cast<unsigned long long>(removedGeneration), static_cast<unsigned long>(reason));
        Log(line);
        return FAILED(reason) ? MMS_OK : MMS_E_FAILED;
    }
};

MmsResult MMS_CALL Prepare(void* user, const MmsDx12ViewportFrameV1* frame) {
    auto& probe = *static_cast<Probe*>(user);
    if (frame->h.minor != MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR || frame->h.size != sizeof(MmsDx12ViewportFrameV1_8))
        return MMS_E_FAILED;
    MmsDx12VideoSampleInfoV1 info{};
    const auto read = probe.Read(frame, info);
    if (read == MMS_E_NOT_FOUND) return probe.Preview(*frame, 0);
    if (read != MMS_OK || probe.earlyPending || !info.sceneRevision || frame->commands || !probe.ReadMode(*frame, probe.earlyMode))
        return MMS_E_FAILED;
    probe.early = info;
    probe.earlyPending = true;
    return MMS_OK;
}

MmsResult MMS_CALL Preprocess(void* user, const MmsDx12ViewportFrameV1* frame) {
    auto& probe = *static_cast<Probe*>(user);
    if (frame->h.minor != MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR || frame->h.size != sizeof(MmsDx12ViewportFrameV1_8))
        return MMS_E_FAILED;
    MmsDx12VideoSampleInfoV1 info{};
    const auto read = probe.Read(frame, info);
    if (read == MMS_E_NOT_FOUND) return probe.Preview(*frame, 1);
    if (read != MMS_OK || probe.pending || !info.sceneRevision || !frame->deviceGeneration || !frame->commands)
        return MMS_E_FAILED;
    uint32_t mode = 0;
    if (!probe.ReadMode(*frame, mode) || (probe.expectEarly &&
        (!probe.earlyPending || !Same(probe.early, info) || probe.earlyMode != mode))) return MMS_E_FAILED;
    probe.earlyPending = false;
    if (!probe.generation) {
        if (info.outputFrame || info.sampleIndex || frame->deviceGeneration == probe.interruptedGeneration)
            return MMS_E_FAILED;
        probe.generation = frame->deviceGeneration;
        auto rejected = info;
        MmsDx12ViewportFrameV1 copy = *frame;
        if (probe.Read(&copy, rejected) != MMS_E_NOT_READY || !Same(info, rejected) ||
            probe.Read(nullptr, rejected) != MMS_E_ARGUMENT || !Same(info, rejected)) return MMS_E_FAILED;
        MmsResult workerResult = MMS_OK, modeResult = MMS_E_THREAD;
        uint32_t rejectedMode = UINT32_MAX;
        std::thread worker([&] {
            workerResult = probe.Read(frame, rejected);
            if (probe.readMode) modeResult = probe.readMode(probe.Base().context, frame, &rejectedMode);
        });
        worker.join();
        if (workerResult != MMS_E_THREAD || !Same(info, rejected) || modeResult != MMS_E_THREAD ||
            rejectedMode != UINT32_MAX) return MMS_E_FAILED;
        if (probe.PreprocessApi().setPreprocess(probe.Base().context, nullptr, nullptr) != MMS_E_BUSY) return MMS_E_FAILED;
        if (probe.setModes && probe.setModes(probe.Base().context, 0) != MMS_E_BUSY) return MMS_E_FAILED;
        probe.exportMode = mode;
        probe.LogGeneration("started");
        probe.Log("video sample info callback access and registration protected");
    }
    if (probe.generation != frame->deviceGeneration || probe.exportMode != mode) return MMS_E_FAILED;
    probe.prepared = info;
    probe.pending = true;
    return MMS_OK;
}

MmsResult MMS_CALL Record(void* user, const MmsDx12ViewportFrameV1* frame) {
    auto& probe = *static_cast<Probe*>(user);
    if (frame->h.minor == MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR) {
        const auto result = probe.Preview(*frame, 2);
        if (result != MMS_OK || !probe.removePreview) return result;
        if (!probe.removedGeneration && ++probe.previewSamples == 2) return probe.RemoveDevice(*frame);
        if (probe.removedGeneration && frame->deviceGeneration != probe.removedGeneration && !probe.recoveredPreview) {
            if (probe.removedDevice || FAILED(frame->device->GetDeviceRemovedReason())) return MMS_E_FAILED;
            probe.Log("video sample info healthy preview after device removal");
            probe.recoveredPreview = true;
        }
        return MMS_OK;
    }
    if (frame->h.minor != MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR || frame->h.size != sizeof(MmsDx12ViewportFrameV1_9))
        return MMS_E_FAILED;
    const auto& video = *reinterpret_cast<const MmsDx12ViewportFrameV1_9*>(frame);
    const auto& accumulation = video.scene.replay.preview.accumulation;
    MmsDx12VideoSampleInfoV1 info{};
    uint32_t mode = 0;
    if (!probe.pending || frame->deviceGeneration != probe.generation || probe.Read(frame, info) != MMS_OK ||
        !Same(info, probe.prepared) || !Same(info, {accumulation.sceneRevision, video.outputFrame,
            video.sampleIndex, video.timelineFrame, video.timelineSeconds}) || !accumulation.requestNextFrame ||
        *accumulation.requestNextFrame || !probe.ReadMode(*frame, mode) || probe.exportMode != mode)
        return MMS_E_FAILED;
    probe.pending = false;
    char line[148]{};
    std::snprintf(line, sizeof(line), "video sample info paired output=%llu sample=%u revision=%llu timeline=%d seconds=%.9f",
        static_cast<unsigned long long>(info.outputFrame), info.sampleIndex, static_cast<unsigned long long>(info.sceneRevision),
        info.timelineFrame, info.timelineSeconds);
    probe.Log(line);
    bool pending = info.sampleIndex < 2;
    const bool odd = (probe.prepared.outputFrame & 1) != 0;
    const bool still = (mode & StillModes) != 0;
    if (still) probe.Log(mode & AlphaModes ? "video sample info alpha still mode" : "video sample info opaque still mode");
    if (mode == MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE) probe.Log("video sample info opaque sequence mode");
    if (mode & AlphaModes) {
        if (mode == MMS_DX12_VIDEO_EXPORT_ALPHA) probe.Log("video sample info alpha mode");
        if (mode == MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA) probe.Log("video sample info alpha sequence mode");
        const float poison[]{1, 0, 1, 1};
        if (info.outputFrame == (still ? 0u : 1u) &&
            (!probe.interruptedGeneration || probe.interruptedGeneration == probe.generation)) {
            if (probe.interruption == Interruption::Cancel) {
                if (!probe.interruptedGeneration) probe.Log(still ? "video sample info awaiting still cancel" :
                    "video sample info awaiting cancel in second output frame");
                probe.interruptedGeneration = probe.generation;
                pending = true;
            }
            if (probe.interruption == Interruption::CallbackError && info.sampleIndex == 1) {
                probe.interruptedGeneration = probe.generation;
                frame->commands->ClearRenderTargetView(frame->colorRtv, poison, 0, nullptr);
                *accumulation.requestNextFrame = 0;
                probe.Log("video sample info intentionally failed final candidate");
                return MMS_E_FAILED;
            }
            if (probe.interruption == Interruption::DeviceRemoval && info.sampleIndex == 1) {
                probe.interruptedGeneration = probe.generation;
                frame->commands->ClearRenderTargetView(frame->colorRtv, poison, 0, nullptr);
                *accumulation.requestNextFrame = 0;
                return probe.RemoveDevice(*frame);
            }
        }
        if (pending) frame->commands->ClearRenderTargetView(frame->colorRtv, poison, 0, nullptr);
        else {
            const D3D12_RECT halfPatch{0, 0, 32, 24};
            const D3D12_RECT opaquePatch{0, 24, 32, 48};
            const float half[]{64 / 255.f, 32 / 255.f, 16 / 255.f, 128 / 255.f};
            const float opaque[]{float(odd), float(!odd), 0, 1};
            frame->commands->ClearRenderTargetView(frame->colorRtv, half, 1, &halfPatch);
            frame->commands->ClearRenderTargetView(frame->colorRtv, opaque, 1, &opaquePatch);
        }
        *accumulation.requestNextFrame = pending;
        return MMS_OK;
    }
    const float color[]{float(!pending && odd), float(!pending && !odd), float(pending), 1};
    frame->commands->ClearRenderTargetView(frame->colorRtv, color, 0, nullptr);
    if (!pending) {
        const D3D12_RECT top{0, 0, LONG(frame->width), LONG(frame->height / 4)};
        const float white[]{1, 1, 1, 1};
        frame->commands->ClearRenderTargetView(frame->colorRtv, white, 1, &top);
    }
    *accumulation.requestNextFrame = pending;
    return MMS_OK;
}

void MMS_CALL Retire(void* user, uint64_t generation) {
    auto& probe = *static_cast<Probe*>(user);
    if (probe.removedDevice && probe.removedGeneration == generation) {
        char line[112]{};
        std::snprintf(line, sizeof(line), "video sample info retired removed device generation=%llu reason=0x%08lx",
            static_cast<unsigned long long>(generation), static_cast<unsigned long>(probe.removedDevice->GetDeviceRemovedReason()));
        probe.Log(line);
        probe.removedDevice.Reset();
    }
    if (probe.generation != generation) return;
    probe.LogGeneration("retired");
    probe.Log(probe.pending || probe.earlyPending ? "video sample info retired unpaired" : "video sample info retired paired");
    probe.generation = 0;
    probe.exportMode = 0;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* user) {
    auto& probe = *static_cast<Probe*>(user);
    const auto& host = *probe.host;
    constexpr auto minor = MMS_DX12_VIEWPORT_VIDEO_SAMPLE_INFO_MINOR;
    const auto query = [&](uint32_t version, uint32_t size, void* out) {
        return host.queryService(host.context, Text(MMS_DX12_VIEWPORT_SERVICE), 1, version, size, out);
    };
    const unsigned char empty[sizeof(probe.api)]{};
    if (query(minor, sizeof(probe.api) - 1, &probe.api) != MMS_E_ARGUMENT ||
        std::memcmp(&probe.api, empty, sizeof(empty)) || query(minor, sizeof(probe.api), &probe.api) != MMS_OK ||
        probe.Base().h.minor != minor || probe.Base().h.size != sizeof(probe.api) || !probe.api.readVideoSampleInfo)
        return MMS_E_FAILED;
    const auto& base = probe.Base();
    if (probe.PreprocessApi().setPreprocess(base.context, Preprocess, &probe) != MMS_OK ||
        base.setCallbacks(base.context, Record, Retire, &probe) != MMS_OK ||
        probe.PreprocessApi().preview.setVideoExportEnabled(base.context, 1) != MMS_OK) return MMS_E_FAILED;
    wchar_t exercise[32]{};
    GetEnvironmentVariableW(L"MMS_TEST_DX12_VIDEO_MODE", exercise, ARRAYSIZE(exercise));
    const bool alphaOnly = wcscmp(exercise, L"alpha-only") == 0;
    const bool sequence = wcscmp(exercise, L"sequence") == 0 || wcscmp(exercise, L"sequence-cancel") == 0;
    const bool stillFail = wcscmp(exercise, L"still-fail") == 0;
    const bool stillCancel = wcscmp(exercise, L"still-cancel") == 0;
    const bool still = wcscmp(exercise, L"still") == 0 || stillFail || stillCancel;
    probe.removePreview = wcscmp(exercise, L"preview-device-loss") == 0;
    if (wcscmp(exercise, L"alpha-device-loss") == 0) probe.interruption = Interruption::DeviceRemoval;
    if (wcscmp(exercise, L"alpha-fail") == 0 || stillFail) probe.interruption = Interruption::CallbackError;
    if (wcscmp(exercise, L"alpha-cancel") == 0 || wcscmp(exercise, L"sequence-cancel") == 0 || stillCancel)
        probe.interruption = Interruption::Cancel;
    if (sequence || still) {
        MmsDx12ViewportApiV1_25 sequenceApi;
        if (query(MMS_DX12_VIEWPORT_IMAGE_SEQUENCE_MINOR, sizeof(sequenceApi), &sequenceApi) != MMS_OK ||
            !sequenceApi.getVideoExportModes ||
            !sequenceApi.videoModes.setVideoExportModes || !sequenceApi.videoModes.readVideoExportMode)
            return MMS_E_FAILED;
        probe.setModes = sequenceApi.videoModes.setVideoExportModes;
        probe.readMode = sequenceApi.videoModes.readVideoExportMode;
        MmsDx12VideoExportModesV1 modes{};
        const auto requested = still ? StillModes : SequenceModes;
        const auto required = VideoModes | SequenceModes | requested;
        if (sequenceApi.getVideoExportModes(base.context, &modes) != MMS_OK || (modes.supported & required) != required ||
            modes.enabled != MMS_DX12_VIDEO_EXPORT_OPAQUE || probe.setModes(base.context, requested) != MMS_OK ||
            sequenceApi.getVideoExportModes(base.context, &modes) != MMS_OK || modes.enabled != requested)
            return MMS_E_FAILED;
        probe.Log(still ? "video sample info still image enabled" : "video sample info image sequence enabled");
    } else if (alphaOnly || wcscmp(exercise, L"alpha") == 0 || probe.interruption != Interruption::None) {
        MmsDx12ViewportApiV1_24 modes;
        if (query(MMS_DX12_VIEWPORT_VIDEO_MODES_MINOR, sizeof(modes), &modes) != MMS_OK ||
            !modes.setVideoExportModes || !modes.readVideoExportMode ||
            modes.setVideoExportModes(base.context, UINT32_MAX) != MMS_E_ARGUMENT ||
            modes.setVideoExportModes(base.context, MMS_DX12_VIDEO_EXPORT_ALPHA | MMS_DX12_VIDEO_EXPORT_OPAQUE) != MMS_OK)
            return MMS_E_FAILED;
        if (alphaOnly && probe.PreprocessApi().preview.setVideoExportEnabled(base.context, 0) != MMS_OK)
            return MMS_E_FAILED;
        probe.setModes = modes.setVideoExportModes;
        probe.readMode = modes.readVideoExportMode;
        probe.Log("video sample info alpha enabled");
    }
    MmsDx12ViewportApiV1_22 prepareApi;
    const auto prepare = query(MMS_DX12_VIEWPORT_FRAME_PREPARE_MINOR, sizeof(prepareApi), &prepareApi);
    if (prepare == MMS_OK) {
        if (!prepareApi.setFramePrepare || prepareApi.setFramePrepare(base.context, Prepare, &probe) != MMS_OK)
            return MMS_E_FAILED;
        probe.expectEarly = true;
    } else if (prepare != MMS_E_VERSION) return prepare;
    const MmsDx12ViewportFrameV1 placeholder{};
    MmsDx12VideoSampleInfoV1 info{};
    if (probe.Read(&placeholder, info) != MMS_E_NOT_READY || !Same(info, {})) return MMS_E_FAILED;
    probe.Log("video sample info probe started");
    return MMS_OK;
}

void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void* user) {
    const auto& probe = *static_cast<Probe*>(user);
    return probe.generation || probe.removedDevice ? MMS_E_BUSY : MMS_OK;
}
void MMS_CALL Destroy(void* user) { delete static_cast<Probe*>(user); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t size, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || size < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
