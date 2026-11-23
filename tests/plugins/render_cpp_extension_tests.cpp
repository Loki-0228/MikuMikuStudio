#include <mms/cpp/render.hpp>
#include <mms/cpp/dx12_viewport.hpp>
#include <cstdio>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

static_assert(!std::is_move_assignable_v<mms::sdk::RenderLease>);
static_assert(!std::is_invocable_v<decltype(&mms::sdk::RenderLease::TransferFrom),
    mms::sdk::RenderLease&, mms::sdk::RenderLease&&>);

namespace {
int checks = 0;
void Check(bool value) { ++checks; if (!value) throw checks; }
struct Host {
    bool failRelease = false, old = false, incomplete = false, badHeader = false;
    unsigned acquired = 0, released = 0, frameSet = 0, frameClear = 0, phaseSet = 0, phaseClear = 0;
    MmsRenderFrameCallbackV1 frameCallback = nullptr;
    MmsRenderPhaseCallbackV1 phaseCallback = nullptr;
    void *frameContext = nullptr, *phaseContext = nullptr;
    MmsRenderApiV1_2 api{};
    MmsHostV1 host{};
    Host() {
        api.h = {sizeof(api), 1, 0}; api.context = this;
        api.query = [](void*, MmsRenderInfoV1*) -> MmsResult { return MMS_OK; };
        api.acquireLease = [](void* c, const MmsRenderLeaseDescV1*, MmsHandle* h) -> MmsResult {
            *h = ++static_cast<Host*>(c)->acquired; return MMS_OK;
        };
        api.releaseLease = [](void* c, MmsHandle) -> MmsResult {
            auto& h = *static_cast<Host*>(c); ++h.released; return h.failRelease ? MMS_E_BUSY : MMS_OK;
        };
        api.setFrameCallback = [](void* c, MmsRenderFrameCallbackV1 cb, void* user) -> MmsResult { auto& h=*static_cast<Host*>(c); ++h.frameSet; h.frameCallback=cb; h.frameContext=user; return MMS_OK; };
        api.clearFrameCallback = [](void* c) { ++static_cast<Host*>(c)->frameClear; };
        api.setPhaseCallback = [](void* c, MmsRenderPhaseCallbackV1 cb, void* user) -> MmsResult { auto& h=*static_cast<Host*>(c); ++h.phaseSet; h.phaseCallback=cb; h.phaseContext=user; return MMS_OK; };
        api.clearPhaseCallback = [](void* c) { ++static_cast<Host*>(c)->phaseClear; };
        host.h = {sizeof(host), 1, 0}; host.context = this;
        host.queryService = [](void* c, MmsString name, uint32_t major, uint32_t minor, uint32_t size, void* out) -> MmsResult {
            auto& h = *static_cast<Host*>(c);
            if (std::string_view(name.data, size_t(name.bytes)) != "mms.render" || major != 1 || minor > 2) return MMS_E_NOT_FOUND;
            if (h.old && minor != 0) return MMS_E_VERSION;
            const size_t need = minor == 2 ? sizeof(MmsRenderApiV1_2) : minor == 1 ? sizeof(MmsRenderApiV1_1) : sizeof(MmsRenderApiV1);
            if (!out || size < need) return MMS_E_ARGUMENT;
            auto api = h.api; api.h.size = static_cast<uint32_t>(need);
            if (h.badHeader && minor) api.h.size = sizeof(MmsHeader);
            if (h.incomplete) api.clearPhaseCallback = nullptr;
            std::memcpy(out, &api, need); return MMS_OK;
        };
    }
};

struct ViewportHost {
    struct Recorder {
        MmsDx12ViewportRecordV1 record = nullptr;
        MmsDx12ViewportRetireV1 retire = nullptr;
        void* user = nullptr;
    } standard, preview;
    MmsDx12ViewportApiV1_9 table{};
    MmsHostV1 host{};
    MmsResult queryResult = MMS_OK, mutationResult = MMS_OK;
    unsigned standardChanges = 0, previewChanges = 0, modeChanges = 0;
    std::uint32_t exportEnabled = 0;
    bool queried = false;

    MmsDx12ViewportApiV1& Base() { return table.viewport.preview.live.project.base; }

    ViewportHost() {
        Base() = {{sizeof(table), 1, MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR}, this,
            [](void* context, MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
                auto& f = *static_cast<ViewportHost*>(context);
                ++f.standardChanges;
                if (f.mutationResult != MMS_OK) return f.mutationResult;
                if (f.preview.record) return MMS_E_BUSY;
                f.standard = {record, retire, user};
                return MMS_OK;
            }};
        table.viewport.preview.setPreviewCallbacks = [](void* context, MmsDx12ViewportRecordV1 record,
                                                         MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
            auto& f = *static_cast<ViewportHost*>(context);
            ++f.previewChanges;
            if (f.mutationResult != MMS_OK) return f.mutationResult;
            if (f.standard.record) return MMS_E_BUSY;
            f.preview = {record, retire, user};
            return MMS_OK;
        };
        table.setVideoExportEnabled = [](void* context, uint32_t enabled) -> MmsResult {
            auto& f = *static_cast<ViewportHost*>(context);
            ++f.modeChanges;
            if (f.mutationResult != MMS_OK) return f.mutationResult;
            if (enabled > 1) return MMS_E_ARGUMENT;
            f.exportEnabled = enabled;
            return MMS_OK;
        };
        host.h = {sizeof(host), 1, 0};
        host.context = this;
        host.queryService = [](void* context, MmsString name, uint32_t major, uint32_t minor, uint32_t size,
                               void* out) -> MmsResult {
            auto& f = *static_cast<ViewportHost*>(context);
            f.queried = std::string_view(name.data, size_t(name.bytes)) == MMS_DX12_VIEWPORT_SERVICE &&
                major == 1 && minor == MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR && size == sizeof(f.table);
            if (!f.queried || !out) return MMS_E_ARGUMENT;
            std::memcpy(out, &f.table, sizeof(f.table));
            return f.queryResult;
        };
    }
};

struct VideoFrame {
    MmsDx12ViewportFrameV1_9 frame{};
    std::uint32_t request = 0;
    MmsDx12ViewportFrameV1_3& Accumulation() { return frame.scene.replay.preview.accumulation; }
    MmsDx12ViewportFrameV1& Base() { return Accumulation().lighting.geometry.base; }
    VideoFrame() {
        auto& base = Base();
        base.h = {sizeof(frame), 1, MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR};
        base.deviceGeneration = 17;
        base.width = 1920;
        base.height = 960;
        Accumulation().sceneRevision = 73;
        Accumulation().requestNextFrame = &request;
        frame.timelineFrame = -7;
        frame.timelineSeconds = -0.22;
    }
};

struct VideoRecorder {
    mms::sdk::Dx12ViewportVideoSample sample{};
    bool request = true;
    std::uint64_t retiredGeneration = 0;

    static MmsResult MMS_CALL Record(void* context, const MmsDx12ViewportFrameV1* frame) {
        using Service = mms::sdk::Dx12ViewportVideoServices;
        auto& recorder = *static_cast<VideoRecorder*>(context);
        const auto result = Service::ReadSample(frame, recorder.sample);
        return result == MMS_OK ? Service::SetNextSampleRequested(frame, recorder.request) : result;
    }
    static void MMS_CALL Retire(void* context, uint64_t generation) {
        static_cast<VideoRecorder*>(context)->retiredGeneration = generation;
    }
};

bool SameSample(const mms::sdk::Dx12ViewportVideoSample& a, const mms::sdk::Dx12ViewportVideoSample& b) {
    return a.deviceGeneration == b.deviceGeneration && a.sceneRevision == b.sceneRevision &&
        a.outputFrame == b.outputFrame && a.sampleIndex == b.sampleIndex && a.timelineFrame == b.timelineFrame &&
        a.timelineSeconds == b.timelineSeconds && a.width == b.width && a.height == b.height &&
        a.nextSampleRequested == b.nextSampleRequested;
}

void CheckVideoNegotiation() {
    using namespace mms::sdk;
    Dx12ViewportVideoServices service;
    const auto standard = Dx12ViewportRecorderSlot::Standard;
    Check(!service.ready() && service.SetVideoExportEnabled(true) == MMS_E_NOT_READY);
    Check(service.ClearRecorder(standard) == MMS_E_NOT_READY);
    ViewportHost old;
    old.queryResult = MMS_E_VERSION;
    Check(Dx12ViewportVideoServices::Query(old.host, service) == MMS_E_VERSION && old.queried && !service.ready());
    old.queryResult = MMS_E_NOT_FOUND;
    Check(Dx12ViewportVideoServices::Query(old.host, service) == MMS_E_NOT_FOUND && !service.ready());
    old.queryResult = MMS_OK;
    old.Base().h = {sizeof(MmsDx12ViewportApiV1_7), 1, MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR};
    Check(Dx12ViewportVideoServices::Query(old.host, service) == MMS_E_VERSION && !service.ready());
    old.Base().h.size = sizeof(old.table);
    Check(Dx12ViewportVideoServices::Query(old.host, service) == MMS_E_VERSION && !service.ready());
    old.Base().h.minor = MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR;
    old.Base().h.major = 2;
    Check(Dx12ViewportVideoServices::Query(old.host, service) == MMS_E_VERSION && !service.ready());
    ViewportHost current;
    current.Base().h = {sizeof(MmsDx12ViewportApiV1_11), 1, MMS_DX12_VIEWPORT_EFFECT_CLOCKS_MINOR};
    Check(Dx12ViewportVideoServices::Query(current.host, service) == MMS_OK && current.queried && service.ready());
    const auto& base = service.api().viewport.preview.live.project.base;
    Check(base.h.size == sizeof(current.table) && base.h.minor == MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR &&
        base.context == &current && current.Base().h.minor == MMS_DX12_VIEWPORT_EFFECT_CLOCKS_MINOR);
    auto invalidHost = old.host;
    invalidHost.h.size = 0;
    Check(Dx12ViewportVideoServices::Query(invalidHost, service) == MMS_E_VERSION && service.ready());
    invalidHost = old.host;
    invalidHost.queryService = nullptr;
    Check(Dx12ViewportVideoServices::Query(invalidHost, service) == MMS_E_ARGUMENT && service.ready());
    ViewportHost broken;
    broken.table.setVideoExportEnabled = nullptr;
    Check(Dx12ViewportVideoServices::Query(broken.host, service) == MMS_E_UNSUPPORTED && service.ready() && base.context == &current);
    broken.table.setVideoExportEnabled = current.table.setVideoExportEnabled;
    broken.table.viewport.preview.setPreviewCallbacks = nullptr;
    Check(Dx12ViewportVideoServices::Query(broken.host, service) == MMS_E_UNSUPPORTED && base.context == &current);
}

void CheckVideoRecorder() {
    using namespace mms::sdk;
    ViewportHost host;
    Dx12ViewportVideoServices service;
    VideoRecorder recorder;
    Check(Dx12ViewportVideoServices::Query(host.host, service) == MMS_OK);
    const auto standard = Dx12ViewportRecorderSlot::Standard;
    const auto preview = Dx12ViewportRecorderSlot::PriorityPreview;
    Check(service.SetRecorder(standard, VideoRecorder::Record, nullptr, &recorder) == MMS_E_ARGUMENT);
    Check(service.SetRecorder(standard, nullptr, VideoRecorder::Retire, &recorder) == MMS_E_ARGUMENT);
    Check(service.ClearRecorder(static_cast<Dx12ViewportRecorderSlot>(2)) == MMS_E_ARGUMENT);
    Check(host.standardChanges == 0 && host.previewChanges == 0 && host.modeChanges == 0);
    Check(service.SetRecorder(standard, VideoRecorder::Record, VideoRecorder::Retire, &recorder) == MMS_OK);
    Check(host.standard.record == VideoRecorder::Record && host.standard.retire == VideoRecorder::Retire &&
        host.standard.user == &recorder && host.exportEnabled == 0);
    Check(service.SetVideoExportEnabled(true) == MMS_OK && host.exportEnabled == 1);
    Check(service.SetRecorder(preview, VideoRecorder::Record, VideoRecorder::Retire, &recorder) == MMS_E_BUSY && !host.preview.record);
    host.mutationResult = MMS_E_THREAD;
    Check(service.SetVideoExportEnabled(false) == MMS_E_THREAD && host.exportEnabled == 1);
    host.mutationResult = MMS_E_BUSY;
    Check(service.ClearRecorder(standard) == MMS_E_BUSY && host.standard.user == &recorder);
    Check(service.SetVideoExportEnabled(false) == MMS_E_BUSY && host.exportEnabled == 1);

    VideoFrame frame;
    Check(host.standard.record(host.standard.user, &frame.Base()) == MMS_OK && frame.request == 1);
    Check(recorder.sample.deviceGeneration == 17 && recorder.sample.sceneRevision == 73 && recorder.sample.outputFrame == 0 &&
        recorder.sample.sampleIndex == 0 && recorder.sample.timelineFrame == -7 && recorder.sample.timelineSeconds == -0.22 &&
        recorder.sample.width == 1920 && recorder.sample.height == 960 && !recorder.sample.nextSampleRequested);
    frame.frame.sampleIndex = 1;
    frame.request = 0;
    recorder.request = false;
    Check(host.standard.record(host.standard.user, &frame.Base()) == MMS_OK && frame.request == 0 && recorder.sample.sampleIndex == 1);
    host.standard.retire(host.standard.user, 17);
    Check(recorder.retiredGeneration == 17 && host.standard.user == &recorder);
    host.mutationResult = MMS_OK;
    Check(service.SetVideoExportEnabled(false) == MMS_OK && !host.exportEnabled);
    Check(service.ClearRecorder(standard) == MMS_OK && !host.standard.record && !host.standard.retire && !host.standard.user);
    Check(service.SetRecorder(preview, VideoRecorder::Record, VideoRecorder::Retire, &recorder) == MMS_OK &&
        host.preview.record == VideoRecorder::Record && host.preview.user == &recorder);
    Check(service.ClearRecorder(preview) == MMS_OK && !host.preview.record && !host.preview.retire && !host.preview.user);
}

void CheckVideoSampleMismatch() {
    using namespace mms::sdk;
    using Service = Dx12ViewportVideoServices;
    VideoFrame frame;
    auto& base = frame.Base();
    Dx12ViewportVideoSample sample;
    frame.request = 1;
    Check(Service::ReadSample(&base, sample) == MMS_OK && sample.nextSampleRequested);
    const auto initial = sample;
    const auto rejects = [&](const MmsDx12ViewportFrameV1* input, MmsResult expected) {
        const auto before = frame.request;
        Check(Service::ReadSample(input, sample) == expected && SameSample(sample, initial));
        Check(Service::SetNextSampleRequested(input, false) == expected && frame.request == before);
    };
    rejects(nullptr, MMS_E_ARGUMENT);
    base.h.major = 2;
    rejects(&base, MMS_E_VERSION);
    base.h.major = 1;
    base.h.minor = MMS_DX12_VIEWPORT_SCENE_OBJECTS_MINOR;
    rejects(&base, MMS_E_UNSUPPORTED);
    base.h.minor = MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR;
    base.h.size = sizeof(MmsDx12ViewportFrameV1_8);
    rejects(&base, MMS_E_VERSION);
    base.h.size = sizeof(frame.frame);
    frame.Accumulation().requestNextFrame = nullptr;
    rejects(&base, MMS_E_ARGUMENT);
    frame.Accumulation().requestNextFrame = &frame.request;
    frame.request = 2;
    rejects(&base, MMS_E_ARGUMENT);
    frame.request = 1;
    base.deviceGeneration = 0;
    rejects(&base, MMS_E_ARGUMENT);
    base.deviceGeneration = initial.deviceGeneration;
    base.width = 0;
    rejects(&base, MMS_E_ARGUMENT);
    base.width = initial.width;
    frame.Accumulation().sceneRevision = 0;
    rejects(&base, MMS_E_ARGUMENT);
    frame.Accumulation().sceneRevision = initial.sceneRevision;
    frame.frame.sampleIndex = MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES;
    rejects(&base, MMS_E_ARGUMENT);
    frame.frame.sampleIndex = 0;
    frame.frame.timelineSeconds = std::numeric_limits<double>::quiet_NaN();
    rejects(&base, MMS_E_ARGUMENT);
    frame.frame.timelineSeconds = initial.timelineSeconds;
    frame.frame.sampleIndex = MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES - 1;
    frame.request = 0;
    Check(Service::SetNextSampleRequested(&base, true) == MMS_E_ARGUMENT && frame.request == 0);
    Check(Service::SetNextSampleRequested(&base, false) == MMS_OK && frame.request == 0);
    Check(Service::ReadSample(&base, sample) == MMS_OK && sample.sampleIndex == frame.frame.sampleIndex && !sample.nextSampleRequested);
    base.h.minor = MMS_DX12_VIEWPORT_PREPROCESS_MINOR;
    Check(Service::ReadSample(&base, sample) == MMS_OK);
}
}
int main() {
    try {
        using namespace mms::sdk;
        Host h; RenderServices s; Check(RenderServices::Query(h.host, s) == MMS_OK);
        Check(s.SetFrameCallback(nullptr, nullptr) == MMS_E_NOT_READY);
        Check(s.RequireFrame() == MMS_OK && s.RequirePhase() == MMS_OK);
        auto frame = +[](void*, const MmsRenderInfoV1*) {};
        auto phase = +[](void*, const MmsRenderInfoV1*, uint32_t) {};
        Check(s.SetFrameCallback(frame, &h) == MMS_OK && h.frameCallback == frame && h.frameContext == &h);
        Check(s.ClearFrameCallback() == MMS_OK);
        Check(s.SetPhaseCallback(phase, &h) == MMS_OK && h.phaseCallback == phase && h.phaseContext == &h);
        Check(s.ClearPhaseCallback() == MMS_OK);
        Check(h.frameSet == 1 && h.frameClear == 1 && h.phaseSet == 1 && h.phaseClear == 1);
        RenderLease a, b;
        Check(s.Acquire("a", nullptr, nullptr, a) == MMS_OK && a.get() == 1);
        Check(s.Acquire("b", nullptr, nullptr, a) == MMS_E_BUSY && h.acquired == 1);
        Check(s.Acquire("b", nullptr, nullptr, b) == MMS_OK && b.get() == 2);
        h.failRelease = true; Check(a.Release() == MMS_E_BUSY && a.get() == 1);
        Check(a.TransferFrom(b) == MMS_E_BUSY && a.get() == 1 && b.get() == 2);
        Check(a.TransferFrom(a) == MMS_OK && a.get() == 1);
        h.failRelease = false; Check(a.TransferFrom(b) == MMS_OK && a.get() == 2 && !b.valid());
        Check(a.Release() == MMS_OK && !a.valid());
        Host old; old.old = true; RenderServices basic;
        Check(RenderServices::Query(old.host, basic) == MMS_OK && basic.RequirePhase() == MMS_E_VERSION);
        Host broken; broken.incomplete = true; RenderServices partial;
        Check(RenderServices::Query(broken.host, partial) == MMS_OK && partial.RequirePhase() == MMS_E_UNSUPPORTED);
        Host bad; bad.badHeader = true; RenderServices rejected;
        Check(RenderServices::Query(bad.host, rejected) == MMS_OK && rejected.RequireFrame() == MMS_E_VERSION);
        Check(rejected.RequirePhase() == MMS_E_VERSION);
        CheckVideoNegotiation();
        CheckVideoRecorder();
        CheckVideoSampleMismatch();
        std::printf("render_cpp_extension_tests: %d checks passed\n", checks); return 0;
    } catch (int at) { std::fprintf(stderr, "check %d failed\n", at); return 1; }
}
