#include "../../src/plugins/manager.hpp"
#include "../../src/plugins/dx12_postprocess_host.hpp"
#include "../../src/io/legacy_config_format_provider.hpp"
#include <mms/format_provider.h>
#include <mms/schema_data.h>
#include <fstream>
#include <mms/dx12_deformer.h>
#include <mms/dx12_viewport.h>
#include <wrl/client.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace mikumikustudio {
bool D3D12NativeAvailable() { return false; }
}

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

MmsString S(const char* text) { return {text, std::strlen(text)}; }

struct ProbePlugin {
    MmsHostV1 host{};
    MmsFormatRegistryApiV1 formats{};
    MmsComputeDeformerApiV1 deformers{};
    bool emitNan = false;
};

ProbePlugin* activeProbe = nullptr;

MmsResult MMS_CALL ProbeCreate(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    auto* p = new ProbePlugin();
    p->host = *host;
    activeProbe = p;
    *out = p;
    return MMS_OK;
}
MmsResult MMS_CALL ProbeStart(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (p->host.queryService(p->host.context, S("mms.formats"), 1, 0, sizeof(p->formats), &p->formats) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.compute.deformer"), 1, 0, sizeof(p->deformers), &p->deformers) != MMS_OK) return MMS_E_FAILED;
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void*, const MmsEventV1*) {}
MmsResult MMS_CALL ProbeStop(void*) { return MMS_OK; }
void MMS_CALL ProbeDestroy(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (activeProbe == p) activeProbe = nullptr;
    delete p;
}

MmsResult MMS_CALL TestProbeFormat(void*, MmsString path, MmsFormatProbeResultV1* out) {
    const bool match = path.bytes >= 4 && std::memcmp(path.data + path.bytes - 4, ".vmm", 4) == 0;
    out->supported = match ? 1u : 0u;
    out->confidence = match ? 95u : 0u;
    out->lossFlags = match ? MMS_FORMAT_LOSS_PARTIAL : MMS_FORMAT_LOSS_NONE;
    return MMS_OK;
}

MmsResult MMS_CALL DeformAddX(void*, const MmsDeformerEvalInputV1* in, MmsDeformerEvalOutputV1* out) {
    for (uint32_t i = 0; i < in->vertexCount; ++i) {
        out->outPositions[i * 3 + 0] = in->positions[i * 3 + 0] + 2.0f;
        out->outPositions[i * 3 + 1] = in->positions[i * 3 + 1];
        out->outPositions[i * 3 + 2] = in->positions[i * 3 + 2];
    }
    out->changedCount = in->vertexCount;
    return MMS_OK;
}

MmsResult MMS_CALL DeformScaleX(void* ctx, const MmsDeformerEvalInputV1* in, MmsDeformerEvalOutputV1* out) {
    auto* p = static_cast<ProbePlugin*>(ctx);
    for (uint32_t i = 0; i < in->vertexCount; ++i) {
        out->outPositions[i * 3 + 0] = p->emitNan ? std::numeric_limits<float>::quiet_NaN() : in->positions[i * 3 + 0] * 3.0f;
        out->outPositions[i * 3 + 1] = in->positions[i * 3 + 1];
        out->outPositions[i * 3 + 2] = in->positions[i * 3 + 2];
    }
    out->changedCount = in->vertexCount;
    return MMS_OK;
}
template<class F>
void Measure(const char* name, F run) {
    constexpr unsigned repeats = 200000;
    for (unsigned i = 0; i < 1000; ++i) CHECK(run() == MMS_OK);
    const auto start = std::chrono::steady_clock::now();
    MmsResult result = MMS_OK;
    for (unsigned i = 0; i < repeats; ++i) {
        result = run();
        if (result != MMS_OK) break;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(result == MMS_OK);
    std::printf("%s %.2f ns/call (%u calls)\n", name,
        std::chrono::duration<double, std::nano>(elapsed).count() / repeats, repeats);
}

void BenchmarkDispatch(plugins::Manager& manager, ProbePlugin& p, const MmsDx12DeformerFrameV1& frame, bool dx12) {
    constexpr uint32_t stage = MMS_DEFORMER_STAGE_POST_SKIN;
    const auto& api = p.deformers;
    MmsHandle handles[8]{}, gpuHandle = 0;
    for (int i = 0; i < 8; ++i) {
        const auto id = "org.example.cpu.dispatch." + std::to_string(i);
        MmsDeformerDescV1 desc{plugins::Header<MmsDeformerDescV1>(), S(id.c_str()), stage,
            7 - i, MMS_DEFORMER_FLAG_IN_PLACE_SAFE, 0, nullptr, DeformAddX, nullptr};
        CHECK(api.registerDeformer(api.context, &desc, &handles[i]) == MMS_OK);
    }
    uint32_t gpuCalls = 0;
    auto gpu = [](void* ctx, const MmsDx12DeformerFrameV1*) -> MmsResult {
        ++*static_cast<uint32_t*>(ctx);
        return MMS_OK;
    };
    MmsDeformerDescV1 desc{plugins::Header<MmsDeformerDescV1>(), S("org.example.gpu.dispatch"), stage,
        0, MMS_DEFORMER_FLAG_GPU_DX12, 0, &gpuCalls, nullptr, gpu};
    if (dx12) CHECK(api.registerDeformer(api.context, &desc, &gpuHandle) == MMS_OK);
    const float src[3]{1, 2, 3};
    float dst[3]{};
    MmsDeformerEvalInputV1 in{plugins::Header<MmsDeformerEvalInputV1>(), {{1, 2}, 1}, {0, 30}, 1, 0, src};
    MmsDeformerEvalOutputV1 out{plugins::Header<MmsDeformerEvalOutputV1>(), 1, 0, dst};
    Measure("cpu_8x1", [&] { return api.evaluateStage(api.context, stage, &in, &out); });
    CHECK(dst[0] == 17.f && out.changedCount == 1);
    if (dx12) {
        Measure("gpu_dispatch_mock_1", [&] { return manager.EvaluateGpuDx12Deformers(stage, frame); });
        CHECK(gpuCalls > 0);
        CHECK(api.unregisterDeformer(api.context, gpuHandle) == MMS_OK);
    }
    for (auto handle : handles) CHECK(api.unregisterDeformer(api.context, handle) == MMS_OK);
}

struct LayerCommands {
    unsigned opened = 0, accepted = 0, failClose = 0, retained = 0, before = 0;
    static ID3D12GraphicsCommandList* Begin(void* context) noexcept {
        auto& s = *static_cast<LayerCommands*>(context);
        s.before = s.retained;
        return reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(0x1000 * ++s.opened));
    }
    static bool Finish(void* context, bool recorded) noexcept {
        auto& s = *static_cast<LayerCommands*>(context);
        if (recorded && s.opened != s.failClose) {
            ++s.accepted;
            return true;
        }
        s.retained = s.before;
        return false;
    }
    static MmsResult MMS_CALL Retain(void* context, IUnknown*) {
        ++static_cast<LayerCommands*>(context)->retained;
        return MMS_OK;
    }
    plugins::Dx12PostprocessCommandSink Sink() { return {this, Begin, Finish}; }
};

void TestMixedLayers(plugins::Manager& manager, MmsDx12ViewportApiV1& first) {
    CHECK(manager.AttachInternalPlugin(GetModuleHandleW(nullptr), "org.example.other-layer") == MMS_OK);
    auto& host = activeProbe->host;
    MmsDx12ViewportApiV1 second{};
    CHECK(host.queryService(host.context, S(MMS_DX12_VIEWPORT_SERVICE), 1, 0, sizeof(second), &second) == MMS_OK);
    struct Producer {
        plugins::Manager& manager;
        MmsDx12ViewportApiV1& api;
        const char* names;
        uint32_t request;
        MmsResult result;
        ID3D12GraphicsCommandList* commands = nullptr;
        std::vector<uint64_t> retired;
        bool reentrantEditRejected = true;
    } a{manager, first, "A", 1, MMS_E_FAILED}, b{manager, second, "B", 0, MMS_OK};
    auto produce = [](void* ctx, const MmsDx12ViewportFrameV1* frame) -> MmsResult {
        auto& s = *static_cast<Producer*>(ctx);
        s.commands = frame->commands;
        if (!frame->requestNextFrame || *frame->requestNextFrame) return MMS_E_ARGUMENT;
        *frame->requestNextFrame = s.request;
        MmsDx12FrameLayerV1 layer{plugins::Header<MmsDx12FrameLayerV1>()};
        layer.width = layer.height = 1;
        layer.color = reinterpret_cast<ID3D12Resource*>(s.commands);
        for (const char* name = s.names; *name; ++name) {
            layer.name[0] = *name;
            layer.order = *name;
            if (auto r = s.api.publishLayer(s.api.context, frame, &layer); r != MMS_OK) return r;
        }
        return s.result;
    };
    auto retire = [](void* ctx, uint64_t generation) {
        auto& s = *static_cast<Producer*>(ctx);
        s.retired.push_back(generation);
        s.manager.EndDx12VideoExport(generation);
        s.reentrantEditRejected &= s.api.setLayerProducer(s.api.context, 0, nullptr, nullptr, nullptr) == MMS_E_BUSY;
    };
    std::vector<uint64_t> mainRetired;
    MmsDx12ViewportFrameV1 frame{plugins::Header<MmsDx12ViewportFrameV1>()};
    // Keep callback data alive through teardown even if a check throws mid-session.
    struct Cleanup {
        Producer& a;
        Producer& b;
        MmsDx12ViewportFrameV1& frame;
        ~Cleanup() {
            a.manager.EndDx12VideoExport(frame.deviceGeneration);
            a.api.setCallbacks(a.api.context, nullptr, nullptr, nullptr);
            a.api.setLayerProducer(a.api.context, 0, nullptr, nullptr, nullptr);
            b.api.setLayerProducer(b.api.context, 0, nullptr, nullptr, nullptr);
        }
    } cleanup{a, b, frame};
    CHECK(first.setLayerProducer(first.context, 1, produce, retire, &a) == MMS_OK);
    CHECK(second.setLayerProducer(second.context, 2, produce, retire, &b) == MMS_OK);
    LayerCommands commands;
    uint32_t request = 0;
    frame.deviceGeneration = 8;
    frame.lifetime = &commands;
    frame.retain = LayerCommands::Retain;
    frame.requestNextFrame = &request;
    MmsDx12FrameLayerListV1 list{};
    auto run = [&](unsigned failClose, const MmsDx12VideoSampleInfoV1* video = nullptr) {
        commands = {};
        commands.failClose = failClose;
        request = 0;
        manager.ClearDx12FrameLayers();
        const auto result = manager.RecordDx12LayerProducers(frame, {}, {}, {}, video, 0, commands.Sink());
        CHECK(manager.QueryDx12FrameLayers(list) == MMS_OK);
        return result;
    };
    CHECK(run(0) == MMS_OK && a.commands && b.commands && a.commands != b.commands);
    CHECK(commands.accepted == 1 && commands.retained == 1 && request == 0);
    CHECK(list.count == 1 && list.layers[0].name[0] == 'B');
    a.names = "CA";
    a.result = MMS_OK;
    b.names = "aB"; // Case-insensitive replacement changes order and adds a new entry.
    b.result = MMS_E_FAILED;
    CHECK(run(0) == MMS_OK && request == 1 && commands.retained == 2);
    CHECK(list.count == 2 && list.layers[0].name[0] == 'A' && list.layers[1].name[0] == 'C');
    b.result = MMS_OK;
    CHECK(run(2) == MMS_OK && request == 1 && commands.retained == 2);
    CHECK(list.count == 2 && list.layers[0].name[0] == 'A' && list.layers[1].name[0] == 'C');
    CHECK(run(0) == MMS_OK && request == 1 && commands.accepted == 2);
    CHECK(list.count == 3 && list.layers[2].name[0] == 'a');

    constexpr auto mode = MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE;
    auto recordMain = [](void*, const MmsDx12ViewportFrameV1*) -> MmsResult { return MMS_OK; };
    auto retireMain = [](void* ctx, uint64_t generation) {
        static_cast<std::vector<uint64_t>*>(ctx)->push_back(generation);
    };
    CHECK(first.setCallbacks(first.context, recordMain, retireMain, &mainRetired) == MMS_OK);
    CHECK(first.setVideoExportModes(first.context, mode) == MMS_OK);
    CHECK(manager.BeginDx12VideoExport(9, mode, 8) == MMS_OK);
    frame.isVideoExport = 1;
    MmsDx12VideoSampleInfoV1 video{};
    const auto stale = run(0, &video); // The preview still owns generation 8.
    frame.deviceGeneration = 9;
    CHECK(stale == MMS_E_STALE && commands.opened == 0);
    CHECK(second.setLayerProducer(second.context, 0, nullptr, nullptr, nullptr) == MMS_E_BUSY);
    CHECK(run(2, &video) == MMS_E_FAILED);
    a.result = MMS_E_FAILED;
    CHECK(run(0, &video) == MMS_E_FAILED && commands.opened == 1 && !commands.retained && !request && !list.count);
    a.result = MMS_OK;
    a.request = 2;
    CHECK(run(0, &video) == MMS_E_FAILED && commands.opened == 1 && !commands.retained && !request && !list.count);
    manager.EndDx12VideoExport(8);
    CHECK(a.retired.empty() && b.retired.empty());
    manager.EndDx12VideoExport(9);
    manager.EndDx12VideoExport(9);
    CHECK(a.retired == std::vector<uint64_t>{9} && b.retired == a.retired && mainRetired.empty());

    // Cancellation before dispatch and an early producer failure must skip unused registrations.
    frame.deviceGeneration = 10;
    CHECK(manager.BeginDx12VideoExport(10, mode) == MMS_OK);
    manager.EndDx12VideoExport(10);
    CHECK(a.retired.size() == 1 && b.retired.size() == 1 && mainRetired.empty());
    frame.deviceGeneration = 11;
    CHECK(manager.BeginDx12VideoExport(11, mode) == MMS_OK);
    a.request = 0;
    a.result = MMS_E_FAILED;
    CHECK(run(0, &video) == MMS_E_FAILED && commands.opened == 1);
    manager.EndDx12VideoExport(11);
    CHECK(a.retired.size() == 2 && a.retired.back() == 11 && b.retired.size() == 1 && mainRetired.empty());

    // The owner and two layer registrations participate twice and retire once each.
    frame.deviceGeneration = 12;
    CHECK(manager.BeginDx12VideoExport(12, mode) == MMS_OK);
    a.result = MMS_OK;
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(run(0, &video) == MMS_OK && commands.accepted == 2);
        CHECK(manager.RecordDx12ViewportPass(frame, {}, {}, {}, {}, {}, &video) == MMS_OK);
    }
    manager.EndDx12VideoExport(12);
    CHECK(mainRetired == std::vector<uint64_t>{12});
    CHECK(a.retired.size() == 3 && a.retired.back() == 12 && b.retired.size() == 2 && b.retired.back() == 12);
    CHECK(first.setCallbacks(first.context, nullptr, nullptr, nullptr) == MMS_OK);
    manager.RetireDx12Viewport(8);
    manager.RetireDx12Viewport(8);
    CHECK(a.retired.size() == 4 && a.retired.back() == 8 && b.retired.size() == 3 && b.retired.back() == 8);
    frame.deviceGeneration = 13;
    frame.isVideoExport = 0;
    CHECK(run(0) == MMS_OK && commands.accepted == 2);
    CHECK(first.setLayerProducer(first.context, 0, nullptr, nullptr, nullptr) == MMS_OK);
    CHECK(second.setLayerProducer(second.context, 0, nullptr, nullptr, nullptr) == MMS_OK);
    CHECK(a.retired.size() == 5 && a.retired.back() == 13 && b.retired.size() == 4 && b.retired.back() == 13);
    CHECK(a.reentrantEditRejected && b.reentrantEditRejected && mainRetired.size() == 1);
}

void TestLayerDependencies(HMODULE module, const fs::path& scratch) {
    std::string calls;
    struct Producer {
        std::string& calls;
        char tag;
        char output = 0;
        MmsDx12ViewportApiV1 api{};
        ID3D12Resource* color = nullptr;
        MmsResult result = MMS_OK;
        bool offscreen = false;
        uint64_t revision = 0;
    } replay{calls, 'R'}, independent{calls, 'I'}, consumer{calls, 'C'},
        middle{calls, 'B', 'B'}, optional{calls, 'O'}, writer{calls, 'W', 'A'};
    plugins::Manager manager(scratch, [](const std::string&) {});
    const auto produce = [](void* ctx, const MmsDx12ViewportFrameV1* frame) -> MmsResult {
        auto& p = *static_cast<Producer*>(ctx);
        p.calls.push_back(p.tag);
        p.offscreen = frame->recordOffscreen != nullptr;
        p.revision = frame->sceneRevision;
        if (p.output) {
            MmsDx12FrameLayerV1 layer{plugins::Header<MmsDx12FrameLayerV1>()};
            layer.name[0] = p.output;
            layer.width = layer.height = 1;
            p.color = layer.color = reinterpret_cast<ID3D12Resource*>(frame->commands);
            if (auto r = p.api.publishLayer(p.api.context, frame, &layer); r != MMS_OK) return r;
        }
        return p.result;
    };
    const auto retire = [](void*, uint64_t) {};
    const auto enable = [&](Producer& p, int order) {
        CHECK(p.api.setLayerProducer(p.api.context, order, produce, retire, &p) == MMS_OK);
    };
    const auto attach = [&](Producer& p, const char* id, int order, const std::vector<std::string>& caps) {
        CHECK(manager.AttachInternalPlugin(module, id, plugins::Manager::MemberAccess::None, caps) == MMS_OK);
        CHECK(activeProbe);
        const auto& host = activeProbe->host;
        CHECK(host.queryService(host.context, S(MMS_DX12_VIEWPORT_SERVICE), 1, 0,
            sizeof(p.api), &p.api) == MMS_OK);
        enable(p, order);
    };
    LayerCommands commands;
    MmsDx12ViewportFrameV1 frame{plugins::Header<MmsDx12ViewportFrameV1>()};
    frame.deviceGeneration = 14;
    frame.lifetime = &commands;
    frame.retain = LayerCommands::Retain;
    const auto run = [&](unsigned failClose = 0, const MmsDx12VideoSampleInfoV1* sample = nullptr) {
        calls.clear();
        commands = {};
        commands.failClose = failClose;
        manager.ClearDx12FrameLayers();
        return manager.RecordDx12LayerProducers(frame, {}, {}, {}, sample, 117, commands.Sink());
    };

    attach(replay, "org.example.replay", -1, {"render.layer.replay", "render.layer.write.r",
                                            "render.layer.optional.k"});
    CHECK(!manager.HasDx12LayerProducers());
    CHECK(run() == MMS_E_NOT_FOUND && !commands.opened);
    attach(independent, "mme-native", 10, {});
    CHECK(manager.HasDx12LayerProducers());
    CHECK(run() == MMS_OK && calls == "I");

    // Both registration and numeric order put readers before their writers.
    attach(consumer, "org.example.final", -30, {"render.layer.read.b", "render.layer.optional.r",
        "render.layer.request", "render.layer.prepare-write.k", "render.preview.host-edges"});
    attach(middle, "org.example.middle", -20, {"render.layer.read.a", "render.layer.write.b"});
    attach(optional, "org.example.optional", -10, {"render.layer.optional.a"});
    attach(writer, "org.example.writer", 0, {"render.layer.write.a"});
    CHECK(run() == MMS_OK && calls == "WBCOI" && commands.accepted == 5);
    MmsDx12FrameLayerV1 layer{};
    CHECK(manager.QueryDx12FrameLayer("b", layer) == MMS_OK && layer.color == middle.color);
    CHECK(run(1) == MMS_OK && calls == "WOI" && commands.accepted == 2 && !commands.retained);
    CHECK(manager.QueryDx12FrameLayer("a", layer) == MMS_E_NOT_FOUND);
    writer.result = MMS_E_FAILED;
    CHECK(run() == MMS_OK && calls == "WOI" && !commands.retained);
    writer.result = MMS_OK;
    writer.output = 0;
    CHECK(run() == MMS_OK && calls == "WOI" && commands.accepted == 3);
    writer.output = 'A';
    CHECK(run(2) == MMS_OK && calls == "WBOI" && commands.retained == 1);
    CHECK(manager.QueryDx12FrameLayer("b", layer) == MMS_E_NOT_FOUND);

    // A successful unrelated replacement must invalidate the required input.
    // A rejected replacement must restore both the layer and its publisher.
    enable(writer, -100);
    enable(independent, -50);
    independent.output = 'a';
    CHECK(run() == MMS_OK && calls == "WIO");
    CHECK(manager.QueryDx12FrameLayer("A", layer) == MMS_OK && layer.color == independent.color);
    writer.output = 0;
    CHECK(run() == MMS_OK && calls == "WIO" && commands.retained == 1);
    writer.output = 'A';
    CHECK(run(2) == MMS_OK && calls == "WIBCO");
    CHECK(manager.QueryDx12FrameLayer("A", layer) == MMS_OK && layer.color == writer.color);
    independent.output = 0;
    CHECK(writer.api.setLayerProducer(writer.api.context, 0, nullptr, nullptr, nullptr) == MMS_OK);
    CHECK(run() == MMS_E_CONFLICT && !commands.opened);
    enable(writer, 0);
    CHECK(run() == MMS_OK && calls == "IWBCO" && commands.accepted == 5);

    // A request may succeed without a key-light marker. Only the active
    // material owner receives offscreen recording and the radiance revision.
    struct Request {
        Producer& reader;
        bool locked = false;
        MmsResult result = MMS_OK;
    } request{consumer};
    const auto prepare = [](void* ctx, const MmsDx12ViewportFrameV1* target) -> MmsResult {
        auto& r = *static_cast<Request*>(ctx);
        auto& api = r.reader.api;
        r.reader.calls.push_back('P');
        r.locked = target->commands && !target->recordOffscreen &&
            api.setPreviewCallbacks(api.context, nullptr, nullptr, nullptr) == MMS_E_BUSY &&
            api.setFramePrepare(api.context, nullptr, nullptr) == MMS_E_BUSY;
        return r.result;
    };
    frame.sceneRevision = 19;
    frame.recordOffscreen = [](void*, const MmsDx12OffscreenPassV1*) -> MmsResult { return MMS_OK; };
    replay.output = 'R';
    CHECK(consumer.api.setFramePrepare(consumer.api.context, prepare, &request) == MMS_OK);
    CHECK(replay.api.setCallbacks(replay.api.context, produce, retire, &replay) == MMS_OK);
    CHECK(run() == MMS_OK && calls == "IWBCO");
    frame.vertices = reinterpret_cast<ID3D12Resource*>(uintptr_t(1));
    CHECK(run() == MMS_OK && calls == "IPRWBCO" && request.locked && commands.accepted == 7);
    CHECK(replay.offscreen && replay.revision == 117 && !consumer.offscreen && consumer.revision == 19);
    CHECK(manager.QueryDx12FrameLayer("r", layer) == MMS_OK && layer.color == replay.color);
    request.result = MMS_E_NOT_FOUND;
    CHECK(run() == MMS_OK && calls == "IPWBCO" && commands.accepted == 5);
    request.result = MMS_OK;
    CHECK(run(2) == MMS_OK && calls == "IPWBCO");
    CHECK(run(3) == MMS_OK && calls == "IPRWBCO" && commands.accepted == 6);
    CHECK(manager.QueryDx12FrameLayer("r", layer) == MMS_E_NOT_FOUND);
    CHECK(consumer.api.setPreviewCallbacks(consumer.api.context, produce, retire, &consumer) == MMS_OK);
    CHECK(manager.IsDx12PathTracingPreview(false) && !manager.IsDx12PathTracingPreview(true));
    CHECK(run() == MMS_OK && calls == "IWBCO");
    CHECK(consumer.api.setPreviewCallbacks(consumer.api.context, nullptr, nullptr, nullptr) == MMS_OK);
    constexpr auto mode = MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE;
    CHECK(replay.api.setVideoExportModes(replay.api.context, mode) == MMS_OK);
    CHECK(manager.BeginDx12VideoExport(15, mode, 14) == MMS_OK);
    frame.deviceGeneration = 15;
    frame.isVideoExport = 1;
    MmsDx12VideoSampleInfoV1 video{};
    CHECK(run(0, &video) == MMS_OK && calls == "IPRWBCO");
    CHECK(run(3, &video) == MMS_E_FAILED && calls == "IPR");
    writer.output = 0;
    CHECK(run(0, &video) == MMS_E_FAILED && calls == "IPRW");
    manager.EndDx12VideoExport(15);
    CHECK(manager.Stop());
}

void TestLayers(plugins::Manager& manager, ProbePlugin& p, bool benchmark) {
    MmsDx12ViewportApiV1 api{};
    const auto query = p.host.queryService(p.host.context, S(MMS_DX12_VIEWPORT_SERVICE), 1, 0, sizeof(api), &api);
    if (query == MMS_E_NOT_FOUND) return; // Profile without DX12.
    CHECK(query == MMS_OK);
    struct Layers {
        MmsDx12ViewportApiV1& api;
        uint32_t count;
        uint64_t retired = 0;
    } state{api, benchmark ? MMS_DX12_FRAME_LAYER_MAX : 3u};
    auto produce = [](void* ctx, const MmsDx12ViewportFrameV1* frame) -> MmsResult {
        auto& s = *static_cast<Layers*>(ctx);
        MmsDx12FrameLayerV1 layer{plugins::Header<MmsDx12FrameLayerV1>()};
        layer.color = reinterpret_cast<ID3D12Resource*>(uintptr_t(0x3000));
        layer.width = layer.height = 1;
        for (uint32_t i = 0; i < s.count; ++i) {
            layer.name[0] = static_cast<char>('A' + i);
            layer.order = static_cast<int32_t>(s.count - i - 1);
            if (auto r = s.api.publishLayer(s.api.context, frame, &layer); r != MMS_OK) return r;
        }
        // Replacement ties B and must preserve A's original publication position.
        layer.name[0] = 'a';
        layer.order = static_cast<int32_t>(s.count - 2);
        return s.api.publishLayer(s.api.context, frame, &layer);
    };
    auto retire = [](void* ctx, uint64_t generation) { static_cast<Layers*>(ctx)->retired = generation; };
    CHECK(!manager.HasDx12LayerProducers());
    CHECK(api.setLayerProducer(api.context, 1, produce, retire, &state) == MMS_OK);
    CHECK(manager.HasDx12LayerProducers());
    MmsDx12ViewportFrameV1 frame{plugins::Header<MmsDx12ViewportFrameV1>()};
    frame.deviceGeneration = 7;
    auto record = [&] {
        manager.ClearDx12FrameLayers();
        LayerCommands commands;
        return manager.RecordDx12LayerProducers(frame, {}, {}, {}, nullptr, 0, commands.Sink());
    };
    CHECK(record() == MMS_OK);
    MmsDx12FrameLayerListV1 list{};
    auto read = [&] { return manager.QueryDx12FrameLayers(list); };
    if (benchmark) {
        Measure("layers_publish_16", record);
        Measure("layers_query_16", read);
    }
    CHECK(read() == MMS_OK && list.count == state.count);
    CHECK(list.layers[0].order == 0 && list.layers[state.count - 2].name[0] == 'a' &&
        list.layers[state.count - 1].name[0] == 'B');
    MmsDx12FrameLayerV1 item{};
    CHECK(manager.QueryDx12FrameLayer("A", item) == MMS_OK && item.name[0] == 'a');
    manager.ClearDx12FrameLayers();
    CHECK(read() == MMS_OK && list.count == 0 && !list.layers[0].color);
    CHECK(manager.QueryDx12FrameLayer("A", item) == MMS_E_NOT_FOUND);
    CHECK(api.setLayerProducer(api.context, 0, nullptr, nullptr, nullptr) == MMS_OK);
    CHECK(state.retired == 7 && !manager.HasDx12LayerProducers());
    CHECK(record() == MMS_E_NOT_FOUND);
    TestMixedLayers(manager, api);
}
}  // namespace

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(MmsPluginApiV1)) return MMS_E_ARGUMENT;
    *out = {plugins::Header<MmsPluginApiV1>(), &ProbeCreate, &ProbeStart, &ProbeOnEvent, &ProbeStop, &ProbeDestroy};
    return MMS_OK;
}

int main(int argc, char** argv) {
    try {
        const auto exe = GetModuleHandleW(nullptr);
        CHECK(exe != nullptr);
        wchar_t buf[32768]{};
        const auto len = GetModuleFileNameW(exe, buf, 32768);
        CHECK(len > 0 && len < 32768);
        const auto scratch = fs::path(buf).parent_path() /
            (L"format-compute-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(scratch);

        plugins::Manager manager(scratch, [](const std::string&) {});
        CHECK(manager.AttachInternalPlugin(exe, "org.example.format-compute") == MMS_OK);
        CHECK(activeProbe != nullptr);
        auto& p = *activeProbe;

        // 1. mms.formats 1.0
        MmsFormatProviderDescV1 fdesc{};
        fdesc.h = plugins::Header<MmsFormatProviderDescV1>();
        fdesc.formatId = S("org.example.vmm");
        fdesc.displayName = S("VMM Legacy Config");
        fdesc.extensions = S(".vmm;.vem");
        fdesc.capabilities = MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_CONVERT;
        fdesc.priority = 10;
        fdesc.context = &p;
        fdesc.probe = &TestProbeFormat;
        MmsHandle fh = 0;
        CHECK(p.formats.registerProvider(p.formats.context, &fdesc, &fh) == MMS_OK && fh != 0);
        CHECK(p.formats.registerProvider(p.formats.context, &fdesc, &fh) == MMS_E_CONFLICT);

        MmsSpan infos{}; MmsHandle enumLease = 0;
        CHECK(p.formats.enumerate(p.formats.context, &infos, &enumLease) == MMS_OK && infos.count == 1u && enumLease != 0);
        const auto& info = static_cast<const MmsFormatInfoV1*>(infos.data)[0];
        CHECK(info.priority == 10 && info.capabilities == (MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_CONVERT));
        CHECK(p.formats.releaseLease(p.formats.context, enumLease) == MMS_OK);

        MmsFormatProbeResultV1 probeRes{}; probeRes.h = plugins::Header<MmsFormatProbeResultV1>();
        CHECK(p.formats.probePath(p.formats.context, S("org.example.vmm"), S("C:/scene/test.vmm"), &probeRes) == MMS_OK);
        CHECK(probeRes.supported == 1u && probeRes.confidence == 95u && probeRes.lossFlags == MMS_FORMAT_LOSS_PARTIAL);
        CHECK(p.formats.probePath(p.formats.context, S("org.example.vmm"), S("C:/scene/test.txt"), &probeRes) == MMS_OK);
        CHECK(probeRes.supported == 0u && probeRes.confidence == 0u);
        CHECK(p.formats.unregisterProvider(p.formats.context, fh) == MMS_OK);
        CHECK(p.formats.probePath(p.formats.context, S("org.example.vmm"), S("C:/scene/test.vmm"), &probeRes) == MMS_E_NOT_FOUND);

        // 1b. Real CFG-01 legacy config format provider registered through host mms.formats 1.0
        mikumikustudio::legacy_config::ProviderState cfgState{};
        const MmsFormatProviderDescV1 cfgDesc =
            mikumikustudio::legacy_config::MakeLegacyConfigFormatDescriptor(cfgState, 5);
        MmsHandle cfgHandle = 0;
        CHECK(p.formats.registerProvider(p.formats.context, &cfgDesc, &cfgHandle) == MMS_OK && cfgHandle != 0);
        CHECK(p.formats.enumerate(p.formats.context, &infos, &enumLease) == MMS_OK && infos.count == 1u);
        const auto& cfgInfo = static_cast<const MmsFormatInfoV1*>(infos.data)[0];
        CHECK(cfgInfo.priority == 5 &&
              cfgInfo.capabilities == (MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_PREVIEW));
        CHECK(p.formats.releaseLease(p.formats.context, enumLease) == MMS_OK);
        CHECK(p.formats.probePath(p.formats.context, cfgDesc.formatId, S("C:/scene/sample.emm"), &probeRes) == MMS_OK &&
              probeRes.supported == 1u && probeRes.confidence == 90u);
        CHECK(p.formats.probePath(p.formats.context, cfgDesc.formatId, S("C:/scene/sample.emd"), &probeRes) == MMS_OK &&
              probeRes.supported == 1u && probeRes.confidence == 85u);
        CHECK(p.formats.probePath(p.formats.context, cfgDesc.formatId, S("C:/scene/sample.vmm"), &probeRes) == MMS_OK &&
              probeRes.supported == 1u && probeRes.confidence == 85u && probeRes.lossFlags == MMS_FORMAT_LOSS_PARTIAL);
        CHECK(p.formats.probePath(p.formats.context, cfgDesc.formatId, S("C:/scene/sample.vem"), &probeRes) == MMS_OK &&
              probeRes.supported == 1u && probeRes.confidence == 80u &&
              probeRes.lossFlags == MMS_FORMAT_LOSS_PARTIAL);
        CHECK(p.formats.probePath(p.formats.context, cfgDesc.formatId, S("C:/scene/sample.pmx"), &probeRes) == MMS_OK &&
              probeRes.supported == 0u);

        // 1c. CFG-01 end-to-end .vem prepare -> failing commit retains candidate -> retry commits into mms.data.schema -> export/import round-trip.
        {
            MmsSchemaDataApiV1 schema{};
            CHECK(p.host.queryService(p.host.context, S("mms.data.schema"), 1, 0, sizeof(schema), &schema) == MMS_OK);
            MmsHandle schemaHandle = 0;
            const MmsSchemaDescV1 sdesc{plugins::Header<MmsSchemaDescV1>(), S("org.example.mmv.vem"), 1u, 0u, 64u * 1024u};
            CHECK(schema.registerSchema(schema.context, &sdesc, &schemaHandle) == MMS_OK && schemaHandle != 0);

            const fs::path vemPath = scratch / L"preset_cfg01.vem";
            const std::string vemText =
                "[MMV.Preset]\n"
                "Version=1\n"
                "Layer=0|1|wind.hlsl|WindCS|0.75\n";
            {
                std::ofstream ofs(vemPath, std::ios::binary);
                ofs.write(vemText.data(), static_cast<std::streamsize>(vemText.size()));
            }
            const auto vemUtf8Bytes = vemPath.u8string();
            const std::string vemUtf8(reinterpret_cast<const char*>(vemUtf8Bytes.data()), vemUtf8Bytes.size());

            struct CommitSink {
                MmsSchemaDataApiV1* schema = nullptr;
                MmsObjectRef target{};
                bool failNext = false;
                unsigned attempts = 0;
                std::size_t committedBytes = 0;
            } sink{&schema, MmsObjectRef{{101, 202}, 1}};
            cfgState.userContext = &sink;
            cfgState.onCommit = [](void* ctx, const mikumikustudio::legacy_config::ImportCandidate& cand) -> MmsResult {
                auto& s = *static_cast<CommitSink*>(ctx);
                ++s.attempts;
                if (s.failNext) return MMS_E_FAILED;
                if (cand.status != mikumikustudio::legacy_config::ImportStatus::Ok ||
                    cand.format != mikumikustudio::legacy_config::ConfigFormat::Vem ||
                    cand.vemVersion != 1u || cand.vemLayers.size() != 1u)
                    return MMS_E_ARGUMENT;
                const MmsBytes payload{cand.preservedSource.data(), cand.preservedSource.size()};
                const MmsResult r = s.schema->putBlock(s.schema->context, s.target, S("org.example.mmv.vem"), 1u, payload);
                if (r == MMS_OK) s.committedBytes = cand.preservedSource.size();
                return r;
            };

            MmsHandle candHandle = 0;
            CHECK(cfgDesc.prepare(cfgDesc.context, S(vemUtf8.c_str()), 0u, &candHandle) == MMS_OK && candHandle != 0);
            sink.failNext = true;
            CHECK(cfgDesc.commit(cfgDesc.context, candHandle) == MMS_E_FAILED && sink.attempts == 1u);
            MmsDataBlockMetaV1 meta{}; meta.h = plugins::Header<MmsDataBlockMetaV1>();
            MmsBytes got{}; MmsHandle gotLease = 0;
            CHECK(schema.getBlock(schema.context, sink.target, S("org.example.mmv.vem"), &meta, &got, &gotLease) == MMS_E_NOT_FOUND);

            // Retry commit on preserved candidate succeeds and stores exact .vem bytes.
            sink.failNext = false;
            CHECK(cfgDesc.commit(cfgDesc.context, candHandle) == MMS_OK && sink.attempts == 2u &&
                  sink.committedBytes == vemText.size());
            CHECK(schema.getBlock(schema.context, sink.target, S("org.example.mmv.vem"), &meta, &got, &gotLease) == MMS_OK);
            CHECK(got.bytes == vemText.size() && std::memcmp(got.data, vemText.data(), vemText.size()) == 0);
            CHECK(schema.releaseLease(schema.context, gotLease) == MMS_OK);

            // Simulate project save/reopen via exportBlocks -> fresh object importBlocks.
            MmsBytes exported{}; MmsHandle expLease = 0;
            CHECK(schema.exportBlocks(schema.context, sink.target, &exported, &expLease) == MMS_OK && exported.bytes > 0);
            const std::vector<unsigned char> savedBlob(
                static_cast<const unsigned char*>(exported.data),
                static_cast<const unsigned char*>(exported.data) + exported.bytes);
            CHECK(schema.releaseLease(schema.context, expLease) == MMS_OK);

            const MmsObjectRef reopenedTarget{{303, 404}, 1};
            CHECK(schema.importBlocks(schema.context, reopenedTarget, {savedBlob.data(), savedBlob.size()}) == MMS_OK);
            CHECK(schema.getBlock(schema.context, reopenedTarget, S("org.example.mmv.vem"), &meta, &got, &gotLease) == MMS_OK);
            CHECK(got.bytes == vemText.size() && std::memcmp(got.data, vemText.data(), vemText.size()) == 0);
            CHECK(schema.releaseLease(schema.context, gotLease) == MMS_OK);

            // Cancel path leaves committed block untouched.
            MmsHandle cancelHandle = 0;
            CHECK(cfgDesc.prepare(cfgDesc.context, S(vemUtf8.c_str()), 0u, &cancelHandle) == MMS_OK && cancelHandle != 0);
            cfgDesc.cancel(cfgDesc.context, cancelHandle);
            CHECK(sink.attempts == 2u);

            CHECK(schema.unregisterSchema(schema.context, schemaHandle) == MMS_OK);
        }

        CHECK(p.formats.unregisterProvider(p.formats.context, cfgHandle) == MMS_OK);

        // 2. mms.compute.deformer 1.0
        // The runtime's DX12 build flag is private. Check against the host
        // service compiled under that flag, with no native device in this test.
        MmsDx12ViewportApiV1 viewport{};
        const auto viewportResult = p.host.queryService(p.host.context, S(MMS_DX12_VIEWPORT_SERVICE),
                                                        1, 0, sizeof(viewport), &viewport);
        CHECK(viewportResult == MMS_OK || viewportResult == MMS_E_NOT_FOUND);
        const bool dx12 = viewportResult == MMS_OK;
        const auto gpuResult = dx12 ? MMS_OK : MMS_E_UNSUPPORTED;
        MmsComputeCapsV1 caps{}; caps.h = plugins::Header<MmsComputeCapsV1>();
        CHECK(p.deformers.getCapabilities(p.deformers.context, &caps) == MMS_OK);
        CHECK(caps.computePolicy == MMS_COMPUTE_CPU && caps.cpuThreads >= 1u && caps.maxDeformersPerPlugin >= 32u);
        CHECK(((caps.flags & MMS_DEFORMER_CAP_GPU_DX12) != 0u) == dx12);

        MmsDeformerDescV1 d1{plugins::Header<MmsDeformerDescV1>(), S("org.example.addx"), MMS_DEFORMER_STAGE_POST_SKIN, 10, 0u, 0u, &p, &DeformAddX, nullptr};
        MmsDeformerDescV1 d2{plugins::Header<MmsDeformerDescV1>(), S("org.example.scalex"), MMS_DEFORMER_STAGE_POST_SKIN, 20, 0u, 0u, &p, &DeformScaleX, nullptr};
        MmsHandle dh1 = 0, dh2 = 0;
        CHECK(p.deformers.registerDeformer(p.deformers.context, &d2, &dh2) == MMS_OK);
        CHECK(p.deformers.registerDeformer(p.deformers.context, &d1, &dh1) == MMS_OK);

        // GPU DX12 deformer registration (zero-readback path) & argument validation
        struct GpuDeformState { uint32_t calls = 0; uint32_t lastFlags = 0; } gpuState{};
        auto gpuCb = [](void* ctx, const MmsDx12DeformerFrameV1* frame) noexcept -> MmsResult {
            auto& s = *static_cast<GpuDeformState*>(ctx);
            ++s.calls;
            s.lastFlags = frame ? frame->flags : 0u;
            return MMS_OK;
        };
        MmsDeformerDescV1 dGpu{plugins::Header<MmsDeformerDescV1>(), S("org.example.gpu"), MMS_DEFORMER_STAGE_POST_SKIN, 15, MMS_DEFORMER_FLAG_GPU_DX12, 0u, &gpuState, nullptr, gpuCb};
        MmsHandle dhGpu = UINT64_MAX;
        CHECK(p.deformers.registerDeformer(p.deformers.context, &dGpu, &dhGpu) == gpuResult);
        CHECK(dx12 ? dhGpu != UINT64_MAX && dhGpu != 0 : dhGpu == UINT64_MAX);
        CHECK(manager.HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN) == dx12);
        CHECK(!manager.HasGpuDx12Deformers(MMS_DEFORMER_STAGE_PRE_SKIN));
        MmsDx12DeformerFrameV1 badFrame{}; badFrame.h = plugins::Header<MmsDx12DeformerFrameV1>();
        CHECK(p.deformers.evaluateStageGpuDx12(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &badFrame) == MMS_E_ARGUMENT);
        MmsDx12DeformerFrameV1 fakeFrame{};
        fakeFrame.h = plugins::Header<MmsDx12DeformerFrameV1>();
        fakeFrame.device = reinterpret_cast<ID3D12Device*>(uintptr_t(0x1000));
        fakeFrame.commands = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t(0x2000));
        fakeFrame.vertexBuffer = reinterpret_cast<ID3D12Resource*>(uintptr_t(0x3000));
        fakeFrame.vertexCount = 64u;
        fakeFrame.vertexStride = 48u;
        fakeFrame.flags = MMS_DX12_DEFORMER_DISCONTINUITY;
        CHECK(p.deformers.evaluateStageGpuDx12(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &fakeFrame) == gpuResult);
        CHECK(gpuState.calls == (dx12 ? 1u : 0u) && gpuState.lastFlags == (dx12 ? MMS_DX12_DEFORMER_DISCONTINUITY : 0u));
        CHECK(manager.EvaluateGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN, fakeFrame) == gpuResult);
        CHECK(gpuState.calls == (dx12 ? 2u : 0u));
        const bool chain = argc == 2 && std::strcmp(argv[1], "--gpu-chain") == 0;
        if (chain) {
            // The host records a real UAV barrier between successive callbacks.
            // Keep the normal CPU fixture independent of the DX12 runtime.
            CHECK(dx12);
            using Microsoft::WRL::ComPtr;
            const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> dll(
                LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), FreeLibrary);
            CHECK(dll);
            const auto create = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(dll.get(), "D3D12CreateDevice"));
            ComPtr<ID3D12Device> device;
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> commands;
            ComPtr<ID3D12Resource> vertices;
            CHECK(create && SUCCEEDED(create(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
            CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
            CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(&commands))));
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            D3D12_RESOURCE_DESC buffer{D3D12_RESOURCE_DIMENSION_BUFFER, 0, 4096, 1, 1, 1, DXGI_FORMAT_UNKNOWN,
                {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
            CHECK(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&vertices))));
            auto frame = fakeFrame;
            frame.device = device.Get();
            frame.commands = commands.Get();
            frame.vertexBuffer = vertices.Get();
            auto fail = dGpu, after = dGpu;
            unsigned failures = 0;
            fail.deformerId = S("org.example.gpu.fail");
            fail.order = 16;
            fail.context = &failures;
            fail.evaluateGpuDx12 = [](void* context, const MmsDx12DeformerFrameV1*) noexcept -> MmsResult {
                ++*static_cast<unsigned*>(context);
                return MMS_E_FAILED;
            };
            after.deformerId = S("org.example.gpu.after");
            after.order = 17;
            MmsHandle failing = 0, skipped = 0;
            CHECK(p.deformers.registerDeformer(p.deformers.context, &fail, &failing) == MMS_OK);
            CHECK(p.deformers.registerDeformer(p.deformers.context, &after, &skipped) == MMS_OK);
            CHECK(manager.EvaluateGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN, frame) == MMS_E_FAILED);
            CHECK(gpuState.calls == 3 && failures == 1);
            CHECK(SUCCEEDED(commands->Close()));
            CHECK(p.deformers.unregisterDeformer(p.deformers.context, skipped) == MMS_OK);
            CHECK(p.deformers.unregisterDeformer(p.deformers.context, failing) == MMS_OK);
        }
        if (dx12) CHECK(p.deformers.unregisterDeformer(p.deformers.context, dhGpu) == MMS_OK);
        CHECK(manager.EvaluateGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN, fakeFrame) == gpuResult);
        CHECK(gpuState.calls == (chain ? 3u : dx12 ? 2u : 0u));
        CHECK(!manager.HasGpuDx12Deformers(MMS_DEFORMER_STAGE_POST_SKIN));

        // Input x = 1.0 -> order 10 adds 2.0 (= 3.0) -> order 20 scales * 3.0 (= 9.0)
        const float inPos[6] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
        float outPos[6] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
        MmsDeformerEvalInputV1 evalIn{plugins::Header<MmsDeformerEvalInputV1>(), {{1ull, 2ull}, 1ull}, {0, 30}, 2u, 0u, inPos, nullptr, nullptr};
        MmsDeformerEvalOutputV1 evalOut{plugins::Header<MmsDeformerEvalOutputV1>(), 2u, 0u, outPos, nullptr};
        // Reuse the ID for a dual provider. CPU evaluation remains available
        // in both profiles, even for a stage only dispatched manually.
        auto dual = dGpu;
        dual.stage = MMS_DEFORMER_STAGE_POST_PHYSICS;
        dual.evaluate = DeformAddX;
        MmsHandle dhDual = 0;
        CHECK(p.deformers.registerDeformer(p.deformers.context, &dual, &dhDual) == MMS_OK && dhDual);
        CHECK(p.deformers.evaluateStage(p.deformers.context, dual.stage, &evalIn, &evalOut) == MMS_OK);
        CHECK(evalOut.changedCount == 2u && outPos[0] == 3.f && outPos[3] == 6.f);
        CHECK(manager.HasGpuDx12Deformers(dual.stage) == dx12);
        CHECK(p.deformers.evaluateStageGpuDx12(p.deformers.context, dual.stage, &fakeFrame) == gpuResult);
        CHECK(gpuState.calls == (chain ? 4u : dx12 ? 3u : 0u));
        CHECK(p.deformers.unregisterDeformer(p.deformers.context, dhDual) == MMS_OK);
        CHECK(!manager.HasGpuDx12Deformers(dual.stage));

        CHECK(p.deformers.evaluateStage(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &evalIn, &evalOut) == MMS_OK);
        CHECK(evalOut.changedCount == 2u && std::fabs(outPos[0] - 9.0f) < 1e-5f && std::fabs(outPos[3] - 18.0f) < 1e-5f);

        // Nested stage calls must not alter the enclosing callback's borrowed spans.
        auto nested = [](void* ctx, const MmsDeformerEvalInputV1* in, MmsDeformerEvalOutputV1* out) -> MmsResult {
            auto& api = static_cast<ProbePlugin*>(ctx)->deformers;
            float innerIn[6] = {40, 10, 20, 50, 20, 30}, innerOut[6]{};
            auto src = *in;
            auto dst = *out;
            src.positions = innerIn;
            dst.outPositions = innerOut;
            const auto result = api.evaluateStage(api.context, MMS_DEFORMER_STAGE_POST_SKIN, &src, &dst);
            if (result != MMS_OK || innerOut[0] != 126.f || in->positions[0] != 1.f) return MMS_E_FAILED;
            return DeformAddX(ctx, in, out);
        };
        MmsDeformerDescV1 outer{plugins::Header<MmsDeformerDescV1>(), S("org.example.outer"),
            MMS_DEFORMER_STAGE_PRE_SKIN, 5, MMS_DEFORMER_FLAG_IN_PLACE_SAFE, 0, &p, nested, nullptr};
        auto partial = [](void*, const MmsDeformerEvalInputV1*, MmsDeformerEvalOutputV1* out) -> MmsResult {
            out->outPositions[3] = 42.f;
            out->changedCount = 1;
            return MMS_OK;
        };
        MmsDeformerDescV1 tail{plugins::Header<MmsDeformerDescV1>(), S("org.example.partial"),
            MMS_DEFORMER_STAGE_PRE_SKIN, 6, 0, 0, &p, partial, nullptr};
        MmsHandle outerHandle{}, tailHandle{};
        CHECK(p.deformers.registerDeformer(p.deformers.context, &outer, &outerHandle) == MMS_OK);
        CHECK(p.deformers.registerDeformer(p.deformers.context, &tail, &tailHandle) == MMS_OK);
        float nestedResult[6]{};
        auto outerOutput = evalOut;
        outerOutput.outPositions = nestedResult;
        CHECK(p.deformers.evaluateStage(p.deformers.context, MMS_DEFORMER_STAGE_PRE_SKIN, &evalIn, &outerOutput) == MMS_OK);
        CHECK(nestedResult[0] == 3.f && nestedResult[3] == 42.f && inPos[0] == 1.f);
        CHECK(p.deformers.unregisterDeformer(p.deformers.context, tailHandle) == MMS_OK);
        CHECK(p.deformers.unregisterDeformer(p.deformers.context, outerHandle) == MMS_OK);

        // NaN output rejected atomically without corrupting outPos!
        p.emitNan = true;
        CHECK(p.deformers.evaluateStage(p.deformers.context, MMS_DEFORMER_STAGE_POST_SKIN, &evalIn, &evalOut) == MMS_E_ARGUMENT);
        CHECK(std::fabs(outPos[0] - 9.0f) < 1e-5f && std::fabs(outPos[3] - 18.0f) < 1e-5f);
        p.emitNan = false;

        CHECK(p.deformers.unregisterDeformer(p.deformers.context, dh1) == MMS_OK);
        CHECK(p.deformers.unregisterDeformer(p.deformers.context, dh2) == MMS_OK);

        const bool benchmark = argc == 2 && std::strcmp(argv[1], "--benchmark") == 0;
        if (benchmark) {
            BenchmarkDispatch(manager, p, fakeFrame, dx12);
        } else {
            // Withdraw a later callback and reuse its ID during an evaluation.
            // The nested call sees the new registration, the outer pass skips both.
            struct Mutation {
                MmsComputeDeformerApiV1& api;
                MmsDeformerDescV1 replacement;
                MmsHandle handle{};
                bool switched = false;
            } change{p.deformers, d2};
            change.replacement.deformerId = d1.deformerId;
            change.replacement.order = d1.order;
            auto mutate = [](void* ctx, const MmsDeformerEvalInputV1* in, MmsDeformerEvalOutputV1* out) -> MmsResult {
                auto& s = *static_cast<Mutation*>(ctx);
                if (!s.switched) {
                    s.switched = true;
                    auto& api = s.api;
                    if (api.unregisterDeformer(api.context, s.handle) != MMS_OK ||
                        api.registerDeformer(api.context, &s.replacement, &s.handle) != MMS_OK) return MMS_E_FAILED;
                    float buf[6]{};
                    auto dst = *out;
                    dst.outPositions = buf;
                    if (api.evaluateStage(api.context, s.replacement.stage, in, &dst) != MMS_OK ||
                        buf[0] != 9.f) return MMS_E_FAILED;
                }
                return DeformAddX(ctx, in, out);
            };
            MmsDeformerDescV1 first{plugins::Header<MmsDeformerDescV1>(), S("org.example.mutate"),
                d1.stage, d1.order, 0, 0, &change, mutate, nullptr};
            CHECK(p.deformers.registerDeformer(p.deformers.context, &first, &dh1) == MMS_OK);
            CHECK(p.deformers.registerDeformer(p.deformers.context, &d1, &change.handle) == MMS_OK);
            CHECK(p.deformers.evaluateStage(p.deformers.context, d1.stage, &evalIn, &evalOut) == MMS_OK);
            CHECK(change.switched && outPos[0] == 3.f);
            CHECK(p.deformers.evaluateStage(p.deformers.context, d1.stage, &evalIn, &evalOut) == MMS_OK);
            CHECK(outPos[0] == 9.f);
            CHECK(p.deformers.unregisterDeformer(p.deformers.context, dh1) == MMS_OK);
            CHECK(p.deformers.unregisterDeformer(p.deformers.context, change.handle) == MMS_OK);
        }
        TestLayers(manager, p, benchmark);

        // 3. Resolve() precedence: explicit plugin.json wins over loose manifest-less DLL
        {
            plugins::Discovery disc;
            plugins::Manifest loose{};
            loose.id = "auto.native.mmv4mms";
            loose.entry = L"C:/PLUGINS/MMV4MMS.dll";
            loose.implicitManifest = true;
            plugins::Manifest pkg{};
            pkg.id = "mmv4mms";
            pkg.entry = L"C:/PLUGINS/mmv4mms/MMV4MMS.dll";
            pkg.implicitManifest = false;
            disc.packages = {loose, pkg};
            const auto order = plugins::Resolve(disc, {});
            CHECK(order.size() == 1u && order[0] == 1u);

            // Equal peers keep only the first copy and report the duplicate ID.
            // Disabling that ID must suppress both copies, including the first.
            for (const auto& entry : {pkg, loose}) {
                plugins::Discovery peers;
                peers.packages = {entry, entry};
                std::vector<std::string> duplicates;
                CHECK(plugins::Resolve(peers, {}, &duplicates) == std::vector<size_t>{0});
                CHECK(duplicates == std::vector<std::string>{entry.id});
                peers.config.disabled.insert(entry.id);
                CHECK(plugins::Resolve(peers, {}, &duplicates).empty());
                CHECK(duplicates.empty());
            }
        }

        CHECK(manager.Stop());
        if (dx12 && !benchmark) TestLayerDependencies(exe, scratch / L"layer-dependencies");
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("format_compute_tests: PASS (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
