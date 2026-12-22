#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/dx12_postprocess.h>
#include <cmath>

namespace {
// The isolated host loads one instance. Only a fully submitted, retired
// export advances the expected MOV/MP4 pair to the next clip.
struct Probe {
    const MmsHostV1* host{};
    unsigned retired{}, output{};
    uint64_t generation{};
    unsigned Rate() const {
        constexpr unsigned rates[] = {24, 30, 60};
        return retired < 6 ? rates[retired / 2] : 0;
    }
} probe;

MmsResult MMS_CALL Record(void* user, const MmsDx12PostprocessFrameV1* frame) {
    auto& state = *static_cast<Probe*>(user);
    const unsigned fps = state.Rate();
    const uint32_t mode = state.retired % 2 ? MMS_DX12_VIDEO_EXPORT_OPAQUE : MMS_DX12_VIDEO_EXPORT_ALPHA;
    if (!frame || frame->h.size != sizeof(*frame) || frame->h.major != 1 || frame->h.minor ||
        !frame->device || !frame->commands || !frame->color || !frame->colorRtv.ptr ||
        !frame->deviceGeneration || (state.output && state.generation != frame->deviceGeneration) ||
        frame->width != 320 || frame->height != 240 || frame->exportMode != mode ||
        state.output >= fps || frame->sampleCount != 1 || frame->outputFrame != state.output ||
        !std::isfinite(frame->timelineSeconds) ||
        std::abs(frame->timelineSeconds - (.5 + double(state.output) / fps)) > 1e-7 ||
        frame->timelineFrame != int(15 + 30 * state.output / fps))
        return MMS_E_FAILED;

    // The motion is below this stripe. Decoding its position proves that
    // the command list for this exact output reached the encoder.
    const LONG x = 8 + LONG(4 * state.output);
    const D3D12_RECT marker{x, 8, x + 16, 24};
    const float cyan[4]{0, 1, 1, 1};
    frame->commands->ClearRenderTargetView(frame->colorRtv, cyan, 1, &marker);
    state.generation = frame->deviceGeneration;
    ++state.output;
    return MMS_OK;
}

void MMS_CALL Retire(void* user, uint64_t generation) {
    auto& state = *static_cast<Probe*>(user);
    if (!generation || state.generation != generation || !state.output || state.output != state.Rate()) {
        state.retired = ~0u;
        return;
    }
    ++state.retired;
    state.output = 0;
    state.generation = 0;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** output) {
    probe = {host};
    *output = &probe;
    return MMS_OK;
}
MmsResult MMS_CALL Start(void* user) {
    const auto& host = *static_cast<Probe*>(user)->host;
    constexpr char id[] = MMS_DX12_POSTPROCESS_SERVICE;
    MmsDx12PostprocessApiV1 api{};
    const auto result = host.queryService(host.context, {id, sizeof(id) - 1}, 1, 0, sizeof(api), &api);
    if (result != MMS_OK) return result;
    return api.setPassModes(api.context, 0, 0, MMS_DX12_VIDEO_EXPORT_ALPHA | MMS_DX12_VIDEO_EXPORT_OPAQUE,
                            Record, Retire, user);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void*) { return probe.generation ? MMS_E_BUSY : MMS_OK; }
void MMS_CALL Destroy(void*) {}
}

extern "C" __declspec(dllexport) unsigned __cdecl EncodedTimelineRetirements() { return probe.retired; }
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
