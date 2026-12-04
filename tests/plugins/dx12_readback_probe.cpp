#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <mms/dx12_viewport.h>
#include <mms/dx12_readback.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>

namespace {
using Microsoft::WRL::ComPtr;
MmsDx12ReadbackApiV1 observerApi{};
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
MmsString Text(const char* text) { return {text, std::strlen(text)}; }
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
constexpr size_t count = 4096, offset = 64;
using Bytes = std::array<unsigned char, count>;
unsigned char Pattern(size_t index, unsigned batch) {
    return static_cast<unsigned char>(index * 43 + (index >> 4) + batch * 17);
}

struct Probe {
    MmsHostV1 host{};
    MmsDx12ViewportApiV1 viewport{};
    MmsDx12ReadbackApiV1 api{};
    MmsDx12ReadbackCapsV1 caps{Header<MmsDx12ReadbackCapsV1>()};
    MmsDx12ReadbackScopeV1 scope{Header<MmsDx12ReadbackScopeV1>()};
    MmsHandle ticket{}, cancelled{};
    unsigned batch{};
    bool observer{}, discard{}, pending{}, finished{};

    void Log(const char* message) const { host.log(host.context, 1, Text(message)); }
    MmsDx12ReadbackInfoV1 Info(MmsHandle handle) const {
        MmsDx12ReadbackInfoV1 info{Header<MmsDx12ReadbackInfoV1>()};
        Check(api.query(api.context, handle, &info) == MMS_OK, "query ticket");
        return info;
    }
    void Fail(const char* message) {
        finished = true;
        char line[256];
        std::snprintf(line, sizeof(line), "readback FAIL %s", message);
        Log(line);
    }
};

void VerifyAdapter(Probe& probe, ID3D12Device& device) {
    ComPtr<IDXGIFactory1> factory;
    Check(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))), "create adapter factory");
    const auto luid = device.GetAdapterLuid();
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        Check(SUCCEEDED(factory->EnumAdapters1(i, &adapter)), "find the host device adapter");
        DXGI_ADAPTER_DESC1 desc{};
        Check(SUCCEEDED(adapter->GetDesc1(&desc)), "describe the host device adapter");
        if (desc.AdapterLuid.LowPart != luid.LowPart || desc.AdapterLuid.HighPart != luid.HighPart) continue;
        Check(!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE), "software adapter");
        char line[160];
        std::snprintf(line, sizeof(line), "readback hardware vendor=%04x device=%04x luid=%08x:%08x",
            desc.VendorId, desc.DeviceId, static_cast<unsigned>(luid.HighPart), luid.LowPart);
        probe.Log(line);
        return;
    }
}

ComPtr<ID3D12Resource> Buffer(const MmsDx12ViewportFrameV1& frame, D3D12_HEAP_TYPE type,
                             D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = count + offset;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> resource;
    Check(SUCCEEDED(frame.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        state, nullptr, IID_PPV_ARGS(&resource))), "allocate GPU buffer");
    Check(frame.retain(frame.lifetime, resource.Get()) == MMS_OK, "retain the producer resource");
    return resource;
}

void VerifyCopyRejected(Probe& p, MmsResult expected, size_t capacity) {
    Bytes bytes;
    bytes.fill(0xa5);
    uint64_t written = UINT64_MAX;
    Check(p.api.copyReady(p.api.context, p.ticket, bytes.data(), capacity, &written) == expected &&
        !written && std::all_of(bytes.begin(), bytes.end(), [](auto b) { return b == 0xa5; }),
        "rejected copy must leave destination intact");
}

void MMS_CALL Poll(void* state) {
    auto& p = *static_cast<Probe*>(state);
    try {
        MmsDx12BufferReadbackV1 stale{Header<MmsDx12BufferReadbackV1>()};
        MmsHandle handle = 1;
        Check(p.api.enqueueBuffer(p.api.context, &p.scope, &stale, &handle) == MMS_E_STALE && !handle,
            "expired recording scope accepted");
        // Only query can make progress here. No render, Present or new messages run on this UI thread.
        auto info = p.Info(p.ticket);
        const auto deadline = GetTickCount64() + 10000;
        while (info.state == MMS_DX12_READBACK_SUBMITTED && GetTickCount64() < deadline) {
            Sleep(1);
            info = p.Info(p.ticket);
        }
        Check(info.deviceGeneration == p.scope.deviceGeneration && info.frameSerial == p.scope.frameSerial &&
            info.sourceOffset == offset && info.byteCount == count, "ticket identity or range changed");
        if (p.discard) {
            Check(info.state == MMS_DX12_READBACK_NOT_SUBMITTED && info.result == MMS_E_NOT_READY &&
                !info.flags && !info.chargedBytes, "rejected command list published readback data");
            VerifyCopyRejected(p, MMS_E_NOT_READY, count);
        } else {
            Check(info.state == MMS_DX12_READBACK_READY && info.result == MMS_OK && !info.gpuResult &&
                info.flags == MMS_DX12_READBACK_CPU_BYTES && info.chargedBytes == count, "GPU copy not ready");
            VerifyCopyRejected(p, MMS_E_ARGUMENT, count - 1);
            Bytes bytes{};
            uint64_t written{};
            Check(p.api.copyReady(p.api.context, p.ticket, bytes.data(), bytes.size(), &written) == MMS_OK &&
                written == bytes.size(), "GPU copy returned wrong length");
            for (size_t i = 0; i != bytes.size(); ++i)
                Check(bytes[i] == Pattern(i + offset, p.batch), "GPU copy byte mismatch");
            char name[32];
            std::snprintf(name, sizeof(name), "readback-%u.bin", p.batch);
            FILE* file{};
            Check(fopen_s(&file, name, "wb") == 0, "open readback evidence");
            const auto saved = std::fwrite(bytes.data(), 1, bytes.size(), file);
            Check(std::fclose(file) == 0 && saved == bytes.size(), "save readback evidence");
        }
        const auto canceled = p.Info(p.cancelled);
        Check(canceled.state == MMS_DX12_READBACK_CANCELLED && !canceled.flags && !canceled.chargedBytes,
            "canceled ticket retained charge after submission decision/completion");
        Check(p.api.release(p.api.context, p.ticket) == MMS_OK &&
            p.api.release(p.api.context, p.cancelled) == MMS_OK, "release terminal tickets");
        p.pending = false;
        if (!p.discard && p.batch == 1) {
            Check(p.viewport.requestRedraw(p.viewport.context) == MMS_OK, "request second quota batch");
        } else {
            p.finished = true;
            p.Log(p.discard ? "readback PASS NOT_SUBMITTED" : "readback PASS READY two batches");
        }
    } catch (const std::exception& e) { p.Fail(e.what()); }
}
void MMS_CALL CancelPoll(void*) {}

MmsResult MMS_CALL Record(void* state, const MmsDx12ViewportFrameV1* frame) {
    auto& p = *static_cast<Probe*>(state);
    if (p.pending || p.finished) return MMS_OK;
    try {
        Check(frame && frame->h.size == sizeof(*frame) && frame->device && frame->commands && frame->retain,
            "missing real viewport frame");
        ++p.batch;
        if (p.batch == 1) VerifyAdapter(p, *frame->device);
        const auto previous = p.scope;
        Check(p.api.currentRecording(p.api.context, frame->commands, &p.scope) == MMS_OK && p.scope.recording &&
            p.scope.frameSerial && p.scope.deviceGeneration == frame->deviceGeneration, "get recording scope");
        auto upload = Buffer(*frame, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        auto gpu = Buffer(*frame, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
        const D3D12_RANGE empty{};
        void* mapped{};
        Check(SUCCEEDED(upload->Map(0, &empty, &mapped)) && mapped, "map upload source");
        for (size_t i = 0; i != count + offset; ++i) static_cast<unsigned char*>(mapped)[i] = Pattern(i, p.batch);
        upload->Unmap(0, nullptr);
        frame->commands->CopyBufferRegion(gpu.Get(), 0, upload.Get(), 0, count + offset);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {gpu.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
            D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE};
        frame->commands->ResourceBarrier(1, &barrier);
        const MmsDx12BufferReadbackV1 request{Header<MmsDx12BufferReadbackV1>(), gpu.Get(), nullptr,
            offset, count, D3D12_RESOURCE_STATE_COPY_SOURCE, 0};
        MmsHandle handle{};
        if (p.batch > 1)
            Check(p.api.enqueueBuffer(p.api.context, &previous, &request, &handle) == MMS_E_STALE && !handle,
                "old frame scope worked in new callback");
        for (uint32_t i = 0; i != p.caps.maxClientTickets; ++i) {
            Check(p.api.enqueueBuffer(p.api.context, &p.scope, &request, &handle) == MMS_OK && handle,
                "admit entire ticket quota");
            if (i == 0) p.ticket = handle;
            else if (i == 1) {
                p.cancelled = handle;
                Check(p.api.cancel(p.api.context, handle) == MMS_OK, "cancel recorded ticket");
                const auto info = p.Info(handle);
                Check(info.state == MMS_DX12_READBACK_CANCELLED && info.chargedBytes >= count &&
                    (info.flags & MMS_DX12_READBACK_GPU_PENDING), "cancel dropped GPU charge too early");
            } else {
                Check(p.api.release(p.api.context, handle) == MMS_OK, "release before GPU completion");
                MmsDx12ReadbackInfoV1 info{Header<MmsDx12ReadbackInfoV1>()};
                Check(p.api.query(p.api.context, handle, &info) == MMS_E_NOT_FOUND, "released handle still visible");
            }
        }
        Check(p.api.enqueueBuffer(p.api.context, &p.scope, &request, &handle) == MMS_E_BUSY && !handle,
            "early release freed a pending quota slot");
        const auto recorded = p.Info(p.ticket);
        Check(recorded.state == MMS_DX12_READBACK_RECORDED &&
            recorded.flags == MMS_DX12_READBACK_GPU_PENDING && recorded.chargedBytes > count, "not RECORDED");
        VerifyCopyRejected(p, MMS_E_NOT_READY, count);
        using Foreign = bool (MMS_CALL *)(MmsHandle, ID3D12GraphicsCommandList*, const MmsDx12ReadbackScopeV1*);
        auto module = GetModuleHandleW(L"readback_observer.dll");
        auto foreign = module ? reinterpret_cast<Foreign>(GetProcAddress(module, "ReadbackForeignTicket")) : nullptr;
        Check(foreign && foreign(p.ticket, frame->commands, &p.scope), "foreign owner accessed scope or ticket");
        p.pending = true;
        MmsHandle task{};
        Check(p.host.enqueueUi(p.host.context, Poll, CancelPoll, &p, &task) == MMS_OK, "schedule paused-frame query");
        return p.discard ? MMS_E_FAILED : MMS_OK;
    } catch (const std::exception& e) { p.Fail(e.what()); return MMS_E_FAILED; }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) {
    auto* p = new (std::nothrow) Probe;
    if (!p) return MMS_E_MEMORY;
    p->host = *host;
    constexpr char observerId[] = "test.readback.observer";
    p->observer = info->pluginId.bytes == sizeof(observerId) - 1 &&
        !std::memcmp(info->pluginId.data, observerId, sizeof(observerId) - 1);
    *out = p;
    return MMS_OK;
}
void MMS_CALL Retire(void*, uint64_t) {}
MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    p.discard = GetEnvironmentVariableW(L"MMS_TEST_READBACK_DISCARD", nullptr, 0) != 0;
    auto query = [&](const char* id, unsigned major, unsigned minor, uint32_t bytes, void* out) {
        return p.host.queryService(p.host.context, Text(id), major, minor, bytes, out);
    };
    if (query(MMS_DX12_READBACK_SERVICE, 1, 1, sizeof(p.api), &p.api) != MMS_E_VERSION ||
        query(MMS_DX12_READBACK_SERVICE, 1, 0, sizeof(p.api) - 1, &p.api) != MMS_E_ARGUMENT ||
        query(MMS_DX12_READBACK_SERVICE, 1, 0, sizeof(p.api), &p.api) != MMS_OK ||
        p.api.h.size != sizeof(p.api) || p.api.h.major != 1 || p.api.h.minor ||
        p.api.getCapabilities(p.api.context, &p.caps) != MMS_OK || p.caps.maxClientTickets != 32 ||
        query(MMS_DX12_VIEWPORT_SERVICE, 1, 0, sizeof(p.viewport), &p.viewport) != MMS_OK) return MMS_E_FAILED;
    if (p.observer) {
        observerApi = p.api;
        return MMS_OK;
    }
    return p.viewport.setPreviewCallbacks(p.viewport.context, Record, Retire, &p);
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void*) { return MMS_OK; }
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}
extern "C" __declspec(dllexport) bool MMS_CALL ReadbackForeignTicket(
        MmsHandle ticket, ID3D12GraphicsCommandList* list, const MmsDx12ReadbackScopeV1* scope) {
    auto& api = observerApi;
    if (!api.context) return false;
    MmsDx12ReadbackInfoV1 info{Header<MmsDx12ReadbackInfoV1>()};
    MmsDx12ReadbackScopeV1 own{Header<MmsDx12ReadbackScopeV1>()};
    MmsDx12BufferReadbackV1 request{Header<MmsDx12BufferReadbackV1>()};
    MmsHandle handle = 1;
    return api.query(api.context, ticket, &info) == MMS_E_NOT_FOUND &&
        api.cancel(api.context, ticket) == MMS_E_NOT_FOUND && api.release(api.context, ticket) == MMS_E_NOT_FOUND &&
        api.currentRecording(api.context, list, &own) == MMS_E_NOT_READY &&
        api.enqueueBuffer(api.context, scope, &request, &handle) == MMS_E_STALE && !handle;
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
