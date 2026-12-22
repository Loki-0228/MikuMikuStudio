#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include "../src/render/d3d12_export_history.hpp"
#include "../src/render/playback_fence_wake.hpp"
#include "../src/render/playback_gpu_clock.hpp"
#include "../src/render/playback_native_timing.hpp"

namespace {
using Microsoft::WRL::ComPtr;
using mikumikustudio::WaitD3D12Fence;
using namespace std::chrono_literals;

void Require(bool condition, const char* description) {
    if (!condition) throw std::runtime_error(description);
    std::printf("PASS %s\n", description);
}
}

static void CheckNativeStages() {
    using namespace mikumikustudio::frame_rate::audit;
    NativeStageLog log;
    log.Append(false);
    Require(!log.Enabled() && !log.Begin(), "no native stage storage by default");
    log.Enable(3);
    Require(!log.PendingCommands() && !log.PendingRecycle(), "ordinary CPU timing does not allocate extended stages");
    NativeStageLog detailed;
    detailed.Enable(3, true);
    detailed.Begin();
    detailed.PendingCommands()->front().Mark();
    detailed.Begin();
    detailed.PendingCommands()->back().Mark();
    detailed.Append(true);
    Require(!detailed.CommandsAt(0)->front().qpc.QuadPart && detailed.CommandsAt(0)->back().qpc.QuadPart,
            "only the final attempt supplies command boundaries");
    detailed.Begin();
    detailed.PendingCommands()->front().Mark();
    detailed.Append(false);
    detailed.Append(true);
    Require(!detailed.CommandsAt(1)->front().qpc.QuadPart && !detailed.CommandsAt(2)->front().qpc.QuadPart &&
            !detailed.PendingCommands(), "discard unpresented command stamps and stop at capacity");
    LARGE_INTEGER start{}, end{};
    start.QuadPart = 100;
    end.QuadPart = 150;
    log.Begin()->Mark(NativeStages::Drained);
    log.Retry(false, start, end);
    log.Retry(false, end, start);
    end.QuadPart = 180;
    log.Begin()->Mark(NativeStages::Queue);
    log.Retry(true, start, end);
    auto* finalAttempt = log.Begin();
    finalAttempt->Mark(NativeStages::Slot);
    log.Append(true);
    const auto& first = log[0];
    Require(first.deferred == 1 && first.deferredTicks == 50 && first.rejected == 1 && first.rejectedTicks == 80 &&
            !first.stages.stamps[NativeStages::Queue].qpc.QuadPart && first.stages.stamps[NativeStages::Slot].qpc.QuadPart,
            "keep retry totals and only the successful attempt's stages");
    log.Begin()->Mark(NativeStages::Queue);
    log.Append(false);
    Require(!log[1].stages.stamps[NativeStages::Queue].qpc.QuadPart && !log[1].deferred && !log[1].rejected,
            "drop unpaired stamps and reset retry counts on the next row");
    log.Append(true);
    Require(!log.Begin(), "native stage storage stops at the audit capacity");
}

static void CheckSlotRecycle(bool scene) {
    using mikumikustudio::frame_rate::audit::NativeStageLog;
    using Recycle = NativeStageLog::Recycle;
    NativeStageLog log;
    log.Enable(3, scene, true);
    log.Begin();
    Require(log.PendingRecycle() && bool(log.PendingCommands()) == scene && !log.RecycleAt(0),
            "slot timing is independent of GPU scene timing");
    log.PendingRecycle()->uploads = 99;
    log.PendingRecycle()->indexCopyBytes = 88;
    log.PendingRecycle()->reusedBones = 55;
    log.PendingRecycle()->packedBones = 44;
    log.PendingRecycle()->modelInputTicks = 33;
    log.PendingRecycle()->indexSources.Mark();
    log.PendingRecycle()->topologyRevision = 22;
    log.PendingRecycle()->modelIndexBytes = 11;
    log.PendingRecycle()->skippedIndexBytes = 7;
    log.PendingRecycle()->Mark(Recycle::Mesh);
    log.Begin();
    auto& row = *log.PendingRecycle();
    Require(!row.uploads && !row.indexCopyBytes && !row.reusedBones && !row.packedBones &&
            !row.modelInputTicks && !row.indexSources.qpc.QuadPart && !row.indexSources.cycles &&
            !row.topologyRevision && !row.modelIndexBytes && !row.skippedIndexBytes && !row.stamps[Recycle::Mesh].qpc.QuadPart, "retry clears previous slot metadata and stamps");
    row.slot = 2;
    row.previousSerial = 4294967297ULL;
    row.uploads = 3;
    row.retained = 4;
    row.pipelines = 5;
    row.mipPages = 6;
    row.mipViews = 7;
    row.indexBytes = 4294967300ULL;
    row.indexUploadBytes = 12;
    row.indexCopyBytes = 36;
    row.reusedBones = 17;
    row.packedBones = 43;
    row.modelInputTicks = 4294967310LL;
    row.indexSources.qpc.QuadPart = 1234;
    row.indexSources.cycles = 4294967311ULL;
    row.topologyRevision = 4294967312ULL;
    row.modelIndexBytes = 4294967316ULL;
    row.skippedIndexBytes = 4294967312ULL;
    for (unsigned i = 0; i < Recycle::Count; ++i) {
        row.stamps[i].qpc.QuadPart = 10 + i * 2;
        row.stamps[i].cycles = 11 + i * 2;
    }
    log.Append(true);
    log.Begin();
    log.PendingRecycle()->slot = 1;
    log.PendingRecycle()->Mark(Recycle::Allocator);
    log.Append(false);
    log.Append(true);
    Require(log.RecycleAt(0)->previousSerial == 4294967297ULL &&
            !log.RecycleAt(1)->slot && !log.RecycleAt(1)->stamps[Recycle::Allocator].qpc.QuadPart &&
            !log.RecycleAt(2)->previousSerial && !log.RecycleAt(2)->stamps[Recycle::Gather].qpc.QuadPart,
            "unpresented slots keep CSV alignment without stale values");
    Require(!log.PendingRecycle() && !log.Begin() && !log.RecycleAt(3), "slot timing stops at capacity");

    wchar_t folder[MAX_PATH]{}, name[MAX_PATH]{};
    const auto length = GetTempPathW(MAX_PATH, folder);
    std::FILE* file = nullptr;
    Require(length && length < MAX_PATH && GetTempFileNameW(folder, L"mms", 0, name) &&
            !_wfopen_s(&file, name, L"w+bD"), "open temporary slot timing CSV");
    const std::unique_ptr<std::FILE, decltype(&std::fclose)> close(file, std::fclose);
    NativeStageLog original;
    original.Enable(1, scene);
    original.Append(true);
    for (auto* source : {&original, &log}) {
        source->Header(file); std::fputc('\n', file);
        source->Write(file, 0); std::fputc('\n', file);
    }
    std::rewind(file);
    const auto line = [&] {
        char buffer[4096]{};
        if (!std::fgets(buffer, sizeof(buffer), file)) throw std::runtime_error("missing slot timing CSV line");
        return std::string(buffer);
    };
    auto header = line();
    auto values = line();
    Require(header.find("native_recycle_") == std::string::npos &&
            std::count(header.begin(), header.end(), ',') == std::count(values.begin(), values.end(), ','),
            "ordinary CPU timing retains matching CSV columns without slot details");
    header.pop_back();
    values.pop_back();
    header += ",native_recycle_slot,native_recycle_previous_serial,native_recycle_uploads,"
              "native_recycle_retained,native_recycle_pipelines,native_recycle_mip_pages,native_recycle_mip_views";
    for (const std::string field : {"uploaded", "published", "cleared", "mesh", "allocator", "readback", "timing", "gather"})
        header += ",native_recycle_" + field + "_qpc,native_recycle_" + field + "_cycles";
    header += ",native_index_bytes,native_index_upload_bytes,native_index_copy_bytes,native_bone_reused,native_bone_packed,native_model_input_ticks";
    header += ",native_index_sources_qpc,native_index_sources_cycles,native_topology_revision,native_model_index_bytes,native_index_skipped_bytes";
    values += ",2,4294967297,3,4,5,6,7,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,4294967300,12,36,17,43,4294967310,1234,4294967311,4294967312,4294967316,4294967312";
    Require(line() == header + '\n' && line() == values + '\n', "slot CSV names and values append in the same order");
}

static void CheckSkinStages() {
    using mikumikustudio::frame_rate::audit::GpuClockLog;
    GpuClockLog log;
    log.Enable(3, true, true);
    const auto add = [&](UINT64 serial, UINT64 start, UINT64 end) {
        log.Presented(serial, 7, 1000, 1000, 1000, [](UINT64*, UINT64*) { return E_FAIL; });
        log.Append(serial);
        log.Publish(serial - 1, serial, 7, start, end, 20, 45);
    };
    UINT64 ticks[GpuClockLog::sceneStampCount]{12,17,20,21,23,24,25,26,27,28,29,30,31,32,33,33,34,45};
    const UINT64 dispatch[]{13,16};
    add(1, 12, 17);
    log.PublishScene(0, 2, 7, ticks, 4, 1, true, false, dispatch);
    log.PublishScene(0, 1, 8, ticks, 4, 1, true, false, dispatch);
    log.PublishScene(0, 1, 7, ticks, 4, 1, true, false);
    ticks[0] = 11;
    log.PublishScene(0, 1, 7, ticks, 4, 1, true, false, dispatch);
    ticks[0] = 12;
    const UINT64 invalid[][2]{{11,16}, {14,13}, {13,18}};
    for (const auto& pair : invalid)
        log.PublishScene(0, 1, 7, ticks, 4, 1, true, false, pair);
    Require(!log.SceneAt(0) && !log.SkinAt(0), "reject stale, missing and out-of-range skin queries");
    log.PublishScene(0, 1, 7, ticks, 4, 1, true, false, dispatch);
    const auto* skin = log.SkinAt(0);
    Require(skin && skin->prepare == 1 && skin->dispatch == 3 && skin->finish == 1 &&
            skin->prepare + skin->dispatch + skin->finish == log[0].skinEnd - log[0].skinStart,
            "skin preparation, dispatch and finish partition the original interval");
    add(2, 0, 0);
    log.PublishScene(1, 2, 7, ticks, 4, 1, true, false, dispatch);
    Require(!log.SkinAt(1), "empty geometry rejects leftover dispatch markers");
    log.PublishScene(1, 2, 7, ticks, 4, 1, true, false);
    const auto* empty = log.SkinAt(1);
    Require(empty && !empty->prepare && !empty->dispatch && !empty->finish,
            "empty geometry preserves draw results without reading unresolved skin slots");
    add(3, 12, 17);
    log.PublishScene(2, 3, 7, ticks, 4, 1, true, false, ticks);
    const auto* full = log.SkinAt(2);
    Require(full && !full->prepare && full->dispatch == 5 && !full->finish,
            "dispatch may coincide with either boundary at GPU clock resolution");

    GpuClockLog relative;
    relative.Enable(2, true, true, GpuClockLog::Calibration::Disabled);
    unsigned calls = 0;
    for (UINT64 serial : {1ull, 2ull}) {
        relative.Presented(serial, serial, 1000, serial * 1000, 1000,
            [&](UINT64*, UINT64*) { ++calls; return E_FAIL; });
        relative.Append(serial);
    }
    relative.Publish(0, 1, 2, 12, 17, 20, 45);
    Require(!relative[0].drawStart, "relative-only trace rejects a different queue generation");
    using Readback = GpuClockLog::GeometryReadback;
    for (const auto bad : {Readback{16, 18}, Readback{19, 18}, Readback{18, 21}, Readback{0, 18},
                           Readback{0, 0, 4}, Readback{18, 19, -1}})
        relative.Publish(0, 1, 1, 12, 17, 20, 45, &bad);
    const Readback readback{17, 19, 123};
    relative.Publish(0, 1, 1, 0, 0, 20, 45, &readback);
    Require(!relative[0].drawStart, "reject invalid and stale geometry readback markers");
    relative.Publish(0, 1, 1, 12, 17, 20, 45, &readback);
    relative.PublishScene(0, 1, 1, ticks, 4, 1, true, false, dispatch);
    Require(relative.SceneAt(0) && relative.SceneAt(0)->ticks.front() == 3 &&
            relative.SceneAt(0)->ticks[1] == 2 && relative[0].drawStart == 20 &&
            relative[0].readback.waitTicks == 123, "only actual GPU work augments geometry time");
    Require(!calls && !relative[0].attempted && !relative[1].attempted &&
            relative[0].result == S_FALSE && !relative[0].gpu && !relative[0].cpu &&
            relative[1].generation == 2 && relative[0].frequency == 1000 &&
            relative[0].drawEnd == 45 && relative.SceneAt(0) && relative.SceneAt(0)->samples == 4 &&
            relative.SkinAt(0) && relative.SkinAt(0)->dispatch == 3,
            "relative-only audit retains delayed timestamps without invoking calibration");
}

static void CheckPlaybackClock(ID3D12Device* device) {
    using mikumikustudio::frame_rate::audit::GpuClockLog;
    GpuClockLog log;
    unsigned calls = 0;
    const auto fail = [&](UINT64*, UINT64*) { ++calls; return E_FAIL; };
    log.Presented(1, 7, 1000, 1000, 1000, fail);
    log.Append(1);
    Require(!calls && !log.Enabled(), "ordinary playback never calibrates the queue");
    log.Enable(8, true);
    log.Presented(1, 7, 1000, 1000, 1000, fail);
    log.Append(1);
    log.Publish(0, 1, 7, 12, 17, 20, 45);
    Require(calls == 1 && log[0].attempted && log[0].result == E_FAIL && log[0].drawEnd == 45,
            "failed calibration preserves the markers");
    UINT64 ticks[GpuClockLog::sceneStampCount]{12,17,20,21,23,24,25,26,27,28,29,30,31,32,33,33,34,45};
    log.PublishScene(1, 1, 7, ticks, 4, 1, true, false);
    log.PublishScene(0, 1, 8, ticks, 4, 1, true, false);
    log.PublishScene(0, 2, 7, ticks, 4, 1, true, false);
    ticks[8] = 30;
    log.PublishScene(0, 1, 7, ticks, 4, 1, true, false);
    Require(!log.SceneAt(0) && !log.SceneAt(1), "reject unpaired, stale and unordered scene results");
    ticks[8] = 27;
    log.PublishScene(0, 1, 7, ticks, 4, 1, true, false);
    const auto* scene = log.SceneAt(0);
    UINT64 sum = 0;
    if (scene) for (auto delta : scene->ticks) sum += delta;
    Require(scene && !log.SkinAt(0) && scene->samples == 4 && scene->projectedCopies == 1 && scene->layers && !scene->srgbCopy &&
            scene->viewportDepth == 1 && scene->ticks[11] == 1 &&
            scene->ticks.front() == 1 && scene->ticks.back() == 11 && sum == log[0].drawEnd - log[0].drawStart,
            "scene intervals partition exactly the published draw duration");
    log.Presented(2, 7, 1000, 1249, 1000, fail);
    log.Append(2);
    Require(calls == 1 && !log[1].attempted && !log[1].gpu, "failed probes respect the sampling period");
    log.Publish(1, 1, 7, 4, 5, 8, 9);
    log.Publish(1, 2, 8, 4, 5, 8, 9);
    log.Publish(1, 2, 7, 4, 9, 8, 10);
    log.Publish(1, 2, 7, 0, 0, 10, 8);
    log.Publish(1, 2, 7, 0, 5, 8, 9);
    log.Publish(8, 2, 7, 4, 5, 8, 9);
    Require(!log[1].drawEnd, "discard stale slots, generations and unordered timestamps");
    log.Publish(1, 2, 7, 0, 0, 8, 9);
    Require(log[1].drawEnd == 9 && !log[1].skinEnd, "empty geometry uses only draw markers");
    log.Presented(3, 7, 1000, 1250, 1000, fail);
    log.Append(3);
    log.Presented(1, 8, 1000, 1251, 1000, fail);
    log.Append(1);
    log.Presented(2, 8, 2000, 1252, 1000, fail);
    log.Append(0);
    Require(calls == 4 && log[2].attempted && log[3].generation == 8 && !log[4].serial,
            "sample at the deadline and on queue or frequency changes, discard unpaired presents");

    D3D12_COMMAND_QUEUE_DESC desc{};
    ComPtr<ID3D12CommandQueue> queue;
    Require(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))), "create WARP clock queue");
    UINT64 frequency = 0;
    Require(SUCCEEDED(queue->GetTimestampFrequency(&frequency)) && frequency, "read direct queue frequency");
    log.Presented(1, 9, frequency, 1300, 1000,
                  [&](UINT64* gpu, UINT64* cpu) { return queue->GetClockCalibration(gpu, cpu); });
    log.Append(1);
    const auto& c = log[5];
    Require(c.attempted && c.end.QuadPart >= c.begin.QuadPart &&
            (FAILED(c.result) || (c.gpu && c.cpu)), "record the WARP clock pair or its failure");
    std::printf("clock calibration hr=0x%08lx frequency=%llu gpu=%llu cpu=%llu\n",
                static_cast<unsigned long>(c.result), frequency, c.gpu, c.cpu);
    CheckSkinStages();
}

static void CheckExportHistory(IDXGIFactory4* factory, ID3D12Device* device, HANDLE event) {
    int projectA, projectB;
    ComPtr<ID3D12Fence> previewFence, gate, exportFence;
    const auto createFence = [&](ComPtr<ID3D12Fence>& fence) {
        return SUCCEEDED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
    };
    Require(createFence(previewFence) && createFence(gate) && createFence(exportFence), "create separate preview and export fences");
    const mikumikustudio::Dx12PreviewSubmission source{&projectA, 7, 1};
    const auto ready = [&](const void* app, UINT64 scene, ID3D12Device* target, DWORD timeout) {
        return source.Ready(app,scene,device,target,previewFence.Get(),event,timeout);
    };
    Require(!ready(&projectB,7,device,0) && !ready(&projectA,8,device,0), "reject foreign app and reopened project");
    Require(!ready(&projectA,7,nullptr,0) && !mikumikustudio::Dx12PreviewSubmission{}.Ready(
        &projectA,7,device,device,previewFence.Get(),event,0), "reject absent devices or unsubmitted preview");

    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i,&adapter) == DXGI_ERROR_NOT_FOUND) break;
        ComPtr<ID3D12Device> other;
        if (adapter && SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&other))) &&
            other.Get() != device) {
            // Use an already completed fence so device identity is the only rejection.
            ComPtr<ID3D12Fence> complete;
            Require(SUCCEEDED(device->CreateFence(1,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&complete))) &&
                    !source.Ready(&projectA,7,device,other.Get(),complete.Get(),event,0),
                    "reject a real D3D12 device on another adapter");
            break;
        }
    }

    auto buffer = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES props{}; props.Type = type;
        props.CreationNodeMask = props.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = 4; desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> resource;
        Require(SUCCEEDED(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
                IID_PPV_ARGS(&resource))), "allocate queue handoff buffer");
        return resource;
    };
    auto upload = buffer(D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    auto history = buffer(D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON);
    auto readback = buffer(D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
    constexpr UINT marker = 0xc3164892;
    void* mapped = nullptr;
    Require(SUCCEEDED(upload->Map(0,nullptr,&mapped)), "map producer seed");
    *static_cast<UINT*>(mapped) = marker;
    upload->Unmap(0,nullptr);

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    ComPtr<ID3D12CommandQueue> queues[2];
    ComPtr<ID3D12CommandAllocator> allocators[2];
    ComPtr<ID3D12GraphicsCommandList> lists[2];
    for (size_t i = 0; i < 2; ++i) {
        Require(SUCCEEDED(device->CreateCommandQueue(&queueDesc,IID_PPV_ARGS(&queues[i]))) &&
                SUCCEEDED(device->CreateCommandAllocator(queueDesc.Type,IID_PPV_ARGS(&allocators[i]))) &&
                SUCCEEDED(device->CreateCommandList(0,queueDesc.Type,allocators[i].Get(),nullptr,IID_PPV_ARGS(&lists[i]))),
                "create independent producer/consumer queue and list");
    }
    lists[0]->CopyBufferRegion(history.Get(),0,upload.Get(),0,4);
    lists[1]->CopyBufferRegion(readback.Get(),0,history.Get(),0,4);
    Require(SUCCEEDED(lists[0]->Close()) && SUCCEEDED(lists[1]->Close()), "close queue handoff commands");
    ID3D12CommandList* producer[] = {lists[0].Get()};
    ID3D12CommandList* consumer[] = {lists[1].Get()};
    Require(SUCCEEDED(queues[0]->Wait(gate.Get(),1)), "gate the real preview write");
    queues[0]->ExecuteCommandLists(1,producer);
    Require(SUCCEEDED(queues[0]->Signal(previewFence.Get(),1)), "enqueue preview completion after its write");
    auto wait = std::async(std::launch::async,[&]{ return ready(&projectA,7,device,3000); });
    const bool pending = wait.wait_for(40ms) == std::future_status::timeout;
    Require(SUCCEEDED(gate->Signal(1)), "release preview submission");
    Require(pending && wait.get(), "receipt waits for in-flight preview work");
    queues[1]->ExecuteCommandLists(1,consumer);
    Require(SUCCEEDED(queues[1]->Signal(exportFence.Get(),1)) &&
            SUCCEEDED(WaitD3D12Fence(device,exportFence.Get(),1,event,3000)) &&
            SUCCEEDED(readback->Map(0,nullptr,&mapped)), "complete the independent export read");
    const UINT actual = *static_cast<const UINT*>(mapped);
    readback->Unmap(0,nullptr);
    Require(actual == marker, "export reads the exact value written on the preview queue");
}

int main() {
    try {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D12Device5> device;
        ComPtr<ID3D12Fence> fence;
        Require(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
                SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
                SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))),
                "create private WARP device and fence");
        const std::unique_ptr<void, decltype(&CloseHandle)> spurious(CreateEventW(nullptr, FALSE, TRUE, nullptr), CloseHandle);
        const std::unique_ptr<void, decltype(&CloseHandle)> event(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
        Require(spurious && event, "create fence wait events");
        CheckNativeStages();
        CheckSlotRecycle(false);
        CheckSlotRecycle(true);
        CheckPlaybackClock(device.Get());
        CheckExportHistory(factory.Get(),device.Get(),event.get());
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 1, nullptr, 1000) == E_INVALIDARG,
                "a missing event cannot turn the bounded wait into a synchronous fence wait");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 1, spurious.get(), 1000) == E_FAIL,
                "a signaled event without fence completion is rejected");
        Require(SUCCEEDED(fence->Signal(1)) && WaitD3D12Fence(device.Get(), fence.Get(), 1, event.get(), 1000) == S_OK,
                "a completed fence is accepted");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 2, event.get(), 5) == HRESULT_FROM_WIN32(WAIT_TIMEOUT),
                "an unsignaled fence times out");

        const std::unique_ptr<void, decltype(&CloseHandle)> removal(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
        Require(removal && SUCCEEDED(fence->SetEventOnCompletion(UINT64_MAX, removal.get())),
                "register a device removal notification");
        // Keep the pending synchronous timeout above independent of the UI
        // event, including when a message left the first signal unconsumed.
        mikumikustudio::PlaybackFenceWake playback;
        Require(!playback.Arm(fence.Get(), 0) && !playback.Current(0),
                "no playback wait before the first submission");
        const auto wake = playback.Arm(fence.Get(), 1);
        Require(wake && wake != event.get() && WaitForSingleObject(wake, 1000) == WAIT_OBJECT_0,
                "completion between the busy check and registration wakes immediately");
        Require(playback.Arm(fence.Get(), 1) == wake && WaitForSingleObject(wake, 0) == WAIT_TIMEOUT,
                "repeated checks of one submission do not rearm the consumed wake");
        Require(SetEvent(wake) && playback.Arm(fence.Get(), 2) == wake && !playback.Current(1) &&
                WaitForSingleObject(wake, 0) == WAIT_TIMEOUT,
                "an unconsumed previous signal cannot release the next playback wait");
        Require(SUCCEEDED(fence->Signal(2)) && WaitForSingleObject(wake, 1000) == WAIT_OBJECT_0 &&
                WaitForSingleObject(event.get(), 1000) == WAIT_OBJECT_0,
                "playback and synchronous waits receive independent signals");
        Require(playback.Arm(fence.Get(), 3) == wake, "arm playback before device removal");
        std::promise<void> entering;
        auto entered = entering.get_future();
        auto wait = std::async(std::launch::async, [&] {
            entering.set_value();
            return WaitD3D12Fence(device.Get(), fence.Get(), 3, event.get(), 5000);
        });
        entered.get();
        Require(wait.wait_for(40ms) == std::future_status::timeout, "fence waiter is pending before removal");
        device->RemoveDevice();
        Require(WaitForSingleObject(removal.get(), 2000) == WAIT_OBJECT_0 && fence->GetCompletedValue() == UINT64_MAX,
                "real device removal wakes the fence with the removed sentinel");
        Require(WaitForSingleObject(wake, 2000) == WAIT_OBJECT_0 && fence->GetCompletedValue() == UINT64_MAX,
                "removal also wakes the independent playback notification");
        const HRESULT reason = device->GetDeviceRemovedReason();
        Require(wait.wait_for(500ms) == std::future_status::ready && FAILED(reason) && wait.get() == reason,
                "removal waking a pending waiter returns the device failure");
        Require(WaitD3D12Fence(device.Get(), fence.Get(), 1, event.get(), 1000) == reason,
                "the removed sentinel is rejected even for an earlier fence value");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        return 1;
    }
}
