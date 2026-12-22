// Independent SDK consumer. The producer and reader use different command lists.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <mms/dx12_viewport.h>
#include <mms/dx12_postprocess.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <thread>

namespace {
constexpr unsigned width = 96, height = 64, pitch = 512;
constexpr auto readState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
template<size_t N> MmsString Text(const char (&s)[N]) { return {s, N - 1}; }
struct Probe {
    const MmsHostV1* host{};
    MmsDx12ViewportApiV1 viewport{};
    MmsDx12PostprocessApiV1 post{};
    Microsoft::WRL::ComPtr<ID3D12Resource> pixels;
    std::array<ID3D12Resource*, 3> colors{};
    std::array<unsigned, 3> visits{};
    unsigned reused{}, recreated{};
    unsigned produced{}, consumed{}, verified{}, error{};
} probe;

MmsResult Fail(unsigned line) {
    if (!probe.error) probe.error = line;
    return MMS_E_FAILED;
}
#define REQUIRE(expr) do { if (!(expr)) return Fail(__LINE__); } while (false)

MmsResult MMS_CALL Produce(void*, const MmsDx12ViewportFrameV1* frame) {
    if (!frame->vertices) return MMS_E_NOT_FOUND;
    REQUIRE(frame->h.size == sizeof(*frame) && frame->commands && frame->offscreen && frame->recordSceneView);
    REQUIRE(probe.produced++ == probe.consumed);
    MmsDx12SceneViewV1 request{{sizeof(request), 1, 0}};
    request.width = width;
    request.height = height;
    request.samples = 1;
    request.view[0] = request.view[5] = request.view[10] = request.view[15] = 1.f;
    request.view[13] = -10.f;
    request.view[14] = 10.f;
    request.projection[0] = request.projection[5] = .08f;
    request.projection[10] = .05f;
    request.projection[15] = 1.f;
    request.clearColor[2] = request.clearColor[3] = 1.f;
    MmsDx12FrameLayerV1 result{{sizeof(result), 1, 0}};
    result.width = 123;
    const auto record = [&] { return frame->recordSceneView(frame->offscreen, &request, &result); };
    request.view[12] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(record() == MMS_E_ARGUMENT && result.width == 123);
    request.view[12] = 0;
    request.flags = 1;
    REQUIRE(record() == MMS_E_UNSUPPORTED && result.width == 123);
    request.flags = 0;
    request.excludeCount = 1;
    REQUIRE(record() == MMS_E_ARGUMENT && result.width == 123);
    request.excludeCount = 0;
    if (probe.produced == 1) {
        MmsResult other{};
        std::thread worker([&] { other = record(); });
        worker.join();
        REQUIRE(other == MMS_E_THREAD && result.width == 123);
    }
    const MmsDx12SceneViewExcludeV1 hide{MMS_DX12_OBJECT_MODEL, 0};
    REQUIRE(frame->slot < probe.visits.size());
    const auto visit = probe.visits[frame->slot]++;
    for (unsigned i = 0; i < probe.colors.size(); ++i) {
        request.samples = i == 1 || (i == 2 && visit % 2) ? 2 : 1;
        request.view[12] = i == 1 ? 5.f : -5.f;
        if (i == 2) { request.exclude = &hide; request.excludeCount = 1; }
        REQUIRE(record() == MMS_OK && result.width == width && result.height == height && !result.name[0]);
        REQUIRE(result.color && !result.depth && result.colorFormat == DXGI_FORMAT_B8G8R8A8_UNORM &&
                result.colorState == readState && result.color->GetDesc().SampleDesc.Count == 1);
        // Use a private tag to observe slot reuse without keeping a resource
        // pointer alive across frames. The last camera changes MSAA each visit.
        constexpr GUID tag{0x5b3c5cce, 0xd24b, 0x4f1d, {0x82,0xc2,0x80,0xe5,0xc1,0xbd,0x32,0x29}};
        const unsigned identity = frame->slot * 3 + i + 1;
        unsigned previous{};
        UINT size = sizeof(previous);
        const auto status = result.color->GetPrivateData(tag, &size, &previous);
        if (visit && i != 2) {
            REQUIRE(status == S_OK && previous == identity);
            ++probe.reused;
        } else {
            REQUIRE(status == DXGI_ERROR_NOT_FOUND);
            REQUIRE(SUCCEEDED(result.color->SetPrivateData(tag, sizeof(identity), &identity)));
            if (visit) ++probe.recreated;
        }
        for (unsigned j = 0; j < i; ++j) REQUIRE(result.color != probe.colors[j]);
        probe.colors[i] = result.color;
        std::snprintf(result.name, sizeof result.name, "camera.%u", i);
        REQUIRE(probe.viewport.publishLayer(probe.viewport.context, frame, &result) == MMS_OK);
    }
    return MMS_OK;
}

MmsResult MMS_CALL Consume(void*, const MmsDx12PostprocessFrameV1* frame) {
    if (probe.consumed == probe.produced) return MMS_E_NOT_FOUND;
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = probe.colors.size() * pitch * height;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    REQUIRE(SUCCEEDED(frame->device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&probe.pixels))));
    REQUIRE(frame->retain(frame->lifetime, probe.pixels.Get()) == MMS_OK);
    for (unsigned i = 0; i < probe.colors.size(); ++i) {
        MmsDx12FrameLayerV1 layer{{sizeof(layer), 1, 0}};
        std::snprintf(layer.name, sizeof layer.name, "camera.%u", i);
        REQUIRE(frame->queryData(frame->frameDataContext, Text(MMS_DX12_FRAME_DATA_LAYER),
                                 &layer, sizeof(layer)) == MMS_OK && layer.color == probe.colors[i]);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {layer.color, 0, readState, D3D12_RESOURCE_STATE_COPY_SOURCE};
        frame->commands->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION from{layer.color, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION to{probe.pixels.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        to.PlacedFootprint = {i * pitch * height, {layer.colorFormat, width, height, 1, pitch}};
        frame->commands->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        b.Transition = {layer.color, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, readState};
        frame->commands->ResourceBarrier(1, &b);
    }
    probe.colors = {};
    ++probe.consumed;
    return MMS_OK;
}

void MMS_CALL Retire(void*, uint64_t) { probe.pixels.Reset(); }
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    probe = {};
    probe.host = host;
    *out = &probe;
    return MMS_OK;
}
MmsResult MMS_CALL Start(void* user) {
    const auto& host = *probe.host;
    auto& v = probe.viewport;
    auto& p = probe.post;
    REQUIRE(host.queryService(host.context, Text(MMS_DX12_VIEWPORT_SERVICE), 1, 0, sizeof(v), &v) == MMS_OK);
    REQUIRE(host.queryService(host.context, Text(MMS_DX12_POSTPROCESS_SERVICE), 1, 0, sizeof(p), &p) == MMS_OK);
    REQUIRE(v.setLayerProducer(v.context, 0, Produce, Retire, user) == MMS_OK);
    return p.setPass(p.context, 0, Consume, Retire, user);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void*) { return MMS_OK; }
void MMS_CALL Destroy(void*) { probe = {}; }
}

extern "C" __declspec(dllexport) int __cdecl VerifyPluginViews() {
    std::printf("camera probe produced=%u consumed=%u errorLine=%u\n", probe.produced, probe.consumed, probe.error);
    if (probe.error || !probe.pixels || probe.consumed != probe.verified + 1) return 0;
    void* data = nullptr;
    if (FAILED(probe.pixels->Map(0, nullptr, &data))) return 0;
    unsigned count[3]{}, sum[3]{};
    for (unsigned i = 0; i < 3; ++i)
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                auto* c = static_cast<const unsigned char*>(data) + (i * height + y) * pitch + 4 * x;
                if (c[0] < 250) { ++count[i]; sum[i] += x; }
            }
    const D3D12_RANGE noWrite{};
    probe.pixels->Unmap(0, &noWrite);
    std::printf("camera pixels left=%u right=%u hidden=%u reused=%u recreated=%u\n",
                count[0], count[1], count[2], probe.reused, probe.recreated);
    ++probe.verified;
    if (probe.verified == 6 && (probe.reused < 6 || probe.recreated < 3)) return 0;
    return count[0] > 100 && count[1] > 100 && !count[2] &&
           sum[0] < 36 * count[0] && sum[1] > 60 * count[1];
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
