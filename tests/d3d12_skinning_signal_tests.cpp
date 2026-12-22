#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>
#include <MinHook.h>
#include "mikumikustudio/d3d12_skinning.hpp"
#include "../src/render/d3d12_fence_wait.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <future>
#include <stdexcept>
#include <utility>

namespace {
namespace gpu = mikumikustudio::gpu;
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

void Require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

// The debug layer shares method implementations across queues. Inject only
// on this test's WARP queue and forward all command lists without alteration.
ID3D12CommandQueue* target = nullptr;
HRESULT (STDMETHODCALLTYPE *signalQueue)(ID3D12CommandQueue*, ID3D12Fence*, UINT64);
void (STDMETHODCALLTYPE *executeLists)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
std::atomic<bool> reject{false};
std::atomic<unsigned> refused{0}, accepted{0}, executed{0};

HRESULT STDMETHODCALLTYPE Signal(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value) {
    if (queue == target && reject) {
        ++refused;
        return E_OUTOFMEMORY;
    }
    const auto hr = signalQueue(queue, fence, value);
    if (queue == target && SUCCEEDED(hr)) ++accepted;
    return hr;
}
void STDMETHODCALLTYPE Execute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    if (queue == target) ++executed;
    executeLists(queue, count, lists);
}
HRESULT (STDMETHODCALLTYPE *allocate)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
    const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
ID3D12Device* limitOutput = nullptr;
unsigned reserveFailures = 0;
ID3D12Device* countedDevice = nullptr;
unsigned uploadAllocations = 0;

HRESULT STDMETHODCALLTYPE Allocate(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
        const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
        REFIID iid, void** out) {
    if (device == countedDevice && heap->Type == D3D12_HEAP_TYPE_UPLOAD) ++uploadAllocations;
    if (device == limitOutput && state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS && desc->Width == 2 * 65536) {
        ++reserveFailures;
        if (out) *out = nullptr;
        return E_OUTOFMEMORY;
    }
    return allocate(device, heap, flags, desc, state, clear, iid, out);
}

struct Hooks {
    ComPtr<ID3D12CommandQueue> owner;
    void Install(ID3D12CommandQueue* queue, ID3D12Device* device) {
        owner = queue;
        target = queue;
        auto** methods = *reinterpret_cast<void***>(queue);
        auto** deviceMethods = *reinterpret_cast<void***>(device);
        Require(MH_Initialize() == MH_OK &&
                MH_CreateHook(deviceMethods[27], reinterpret_cast<void*>(&Allocate), reinterpret_cast<void**>(&allocate)) == MH_OK &&
                MH_CreateHook(methods[14], reinterpret_cast<void*>(&Signal), reinterpret_cast<void**>(&signalQueue)) == MH_OK &&
                MH_CreateHook(methods[10], reinterpret_cast<void*>(&Execute), reinterpret_cast<void**>(&executeLists)) == MH_OK &&
                MH_EnableHook(MH_ALL_HOOKS) == MH_OK, "install WARP queue probes");
    }
    ~Hooks() { reject = false; MH_Uninitialize(); target = nullptr; }
};

void CheckOutputReservation(gpu::Skinning& skin) {
    constexpr unsigned count = 65536 / sizeof(gpu::Output);
    std::vector<gpu::Vertex> vertices(count);
    for (auto& v : vertices) v.type = 5;
    vertices.back().position[0] = 9.f;
    const std::vector<std::uint64_t> blocks((count + gpu::kVertexBlockSize - 1) / gpu::kVertexBlockSize, 1);
    gpu::Parameters p{};
    p.geometryRevision = p.positionBase = 1;
    p.positionPrefix = count - 3;
    gpu::Ticket ticket;
    limitOutput = skin.Device();
    const bool ok = skin.Submit(vertices, {{}}, {{}}, p, ticket, nullptr, 0, &blocks);
    limitOutput = nullptr;
    std::vector<gpu::Output> out;
    Require(ok && reserveFailures == 1 && skin.OutputResource(ticket) &&
            skin.OutputResource(ticket)->GetDesc().Width == 65536 && skin.Readback(ticket, out) &&
            out.size() == count && out.back().position[0] == 9.f && skin.ReleaseWorkingBuffers(),
            "retry the required output size when the spare page cannot be allocated");
    std::puts("PASS optional output page rejection and exact-size retry");
}

struct Gate {
    ComPtr<ID3D12Fence> fence;
    ~Gate() { if (fence) fence->Signal(1); }
};

void CheckUploadReuse(gpu::Skinning& skin) {
    // Keep the stream above the 1 MiB seed threshold as block sizes change.
    constexpr unsigned block = gpu::kVertexBlockSize, count = 8192;
    std::vector<gpu::Vertex> vertices(count);
    std::vector<std::uint64_t> revisions(count / block, 1);
    for (auto& v : vertices) v.type = 5;
    const std::vector<gpu::Bone> bones(1);
    const std::vector<gpu::Material> materials(1);
    gpu::Parameters params{};
    params.positionBase = params.geometryRevision = 1;
    const auto submit = [&](gpu::Ticket& t) {
        return skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &revisions);
    };

    // Populate bone and material buffers in every slot. All tickets still
    // reference the same default-heap input. Only the staging copy can move.
    gpu::Ticket original, first, second;
    for (unsigned i = 0; i < 4; ++i)
        Require(submit(original) && original.uploadedVertices == (i ? 0u : count), "share initial vertex input");
    Require(skin.Wait(original), "complete initial upload");
    auto* source = skin.InputResource(original);
    Gate gate;
    Require(SUCCEEDED(skin.Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate.fence))) &&
            SUCCEEDED(skin.Queue()->Wait(gate.fence.Get(), 1)) && skin.RetainForQueuedGraphics(original),
            "hold graphics after the initial upload");
    const auto patch = [&](gpu::Ticket& t, float value) {
        ++params.geometryRevision;
        for (unsigned i : {0u, 2u, 4u, 6u}) {
            vertices[i * block].position[0] = value;
            revisions[i] = params.geometryRevision;
        }
        return submit(t) && t.vertexSeedBytes == count * sizeof(gpu::Vertex) &&
            t.positionDispatches == 1 && t.uploadedVertices == 4 * block;
    };
    countedDevice = skin.Device();
    const bool a = patch(first, 3.f);
    const auto afterFirst = uploadAllocations;
    const bool b = a && patch(second, 7.f);
    countedDevice = nullptr;
    Require(SUCCEEDED(gate.fence->Signal(1)), "release both pending uploads");
    Require(a && b && afterFirst == 0, "reuse completed staging while graphics retains the original input");
    Require(uploadAllocations == 1, "an in-flight scatter upload needs separate staging");
    Require(source && source == skin.InputResource(original) && source != skin.InputResource(first) &&
            source != skin.InputResource(second) && skin.InputResource(first) != skin.InputResource(second),
            "staging reuse leaves all three ticket inputs distinct");
    const auto matches = [&](gpu::Ticket t, float value) {
        std::vector<gpu::Output> out;
        if (!skin.Readback(t, out) || out.size() != count) return false;
        for (unsigned i = 0; i < count; ++i)
            if (out[i].position[0] != (i <= 6 * block && i % (2 * block) == 0 ? value : 0.f)) return false;
        return true;
    };
    Require(matches(first, 3.f) && matches(second, 7.f) && matches(original, 0.f) &&
            skin.ReleaseWorkingBuffers(), "independent sparse uploads survive queue delay and readback");
    std::puts("PASS completed upload donation, in-flight exclusion and retained ticket data");
}

void CheckFinalInput(gpu::Skinning& skin) {
    constexpr unsigned block = gpu::kVertexBlockSize, count = 8192;
    constexpr auto last = gpu::Skinning::InputUse::Final;
    std::vector<gpu::Vertex> vertices(count);
    for (auto& v : vertices) v.type = 5;
    std::vector<std::uint64_t> blocks(count / gpu::kVertexBlockSize, 1);
    gpu::Parameters p{};
    p.geometryRevision = p.positionBase = 1;
    const auto submit = [&](gpu::Ticket& t, bool revisions = true) {
        return skin.Submit(vertices, {{}}, {{}}, p, t, nullptr, 0, revisions ? &blocks : nullptr);
    };
    const auto update = [&](float value) {
        ++p.geometryRevision;
        for (unsigned b : {0u, 2u, 4u, 6u}) {
            vertices[b * block].position[0] = value;
            blocks[b] = p.geometryRevision;
        }
    };
    const auto verify = [&](gpu::Ticket t, float value) {
        std::vector<gpu::Output> out;
        return skin.Readback(t, out) && out.size() == count && out[0].position[0] == value &&
            out[6 * block].position[0] == value && out[1].position[0] == 0;
    };

    gpu::Ticket a, b, c, failed;
    Require(submit(a) && submit(b), "share initial input across two tickets");
    auto* input = skin.InputResource(a);
    auto* output = skin.OutputResource(b);
    auto* bones = skin.BoneResource(b);
    Require(input && skin.InputResource(b) == input && skin.RetainForQueuedGraphics(b, last) &&
            !skin.InputResource(b) && skin.OutputResource(b) == output && skin.BoneResource(b) == bones &&
            skin.RetainForQueuedGraphics(b) && !skin.InputResource(b) && verify(b, 0),
            "return only the input, keeping output-only graphics and readback");
    update(1);
    Require(submit(c) && skin.InputResource(c) != input && c.vertexSeedBytes && skin.InputResource(a) == input &&
            verify(c, 1) && verify(a, 0) && skin.ReleaseWorkingBuffers(), "another input borrower pins the stream");

    Require(submit(a) && skin.Wait(a), "complete the initial compute");
    input = skin.InputResource(a);
    Gate gate;
    Require(SUCCEEDED(skin.Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate.fence))) &&
            SUCCEEDED(skin.Queue()->Wait(gate.fence.Get(), 1)) && skin.RetainForQueuedGraphics(a, last),
            "hold the final graphics read");
    update(2);
    const bool submitted = submit(b);
    Require(SUCCEEDED(gate.fence->Signal(1)) && submitted && b.vertexSeedBytes &&
            skin.InputResource(b) != input && verify(a, 1) && verify(b, 2) &&
            skin.ReleaseWorkingBuffers(), "in-flight graphics still needs its own input");

    Require(submit(a) && submit(b), "share a completed input");
    input = skin.InputResource(a);
    reject = true;
    const bool signaled = skin.RetainForQueuedGraphics(a, last);
    reject = false;
    Require(!signaled && skin.InputResource(a) == input && skin.RetainForQueuedGraphics(a, last) &&
            skin.RetainForQueuedGraphics(b, last) && verify(b, 2), "failed signal cannot end a borrow");
    update(3);
    vertices[0].type = 6;
    Require(!submit(failed) && !failed.fence, "reject an invalid in-place patch");
    vertices[0].type = 5;
    Require(submit(c) && skin.InputResource(c) == input && !c.vertexSeedBytes && c.positionDispatches == 1 &&
            c.uploadedVertices == 4 * block && verify(a, 2) && verify(b, 2) && verify(c, 3),
            "reuse the returned input without displacing either old output");
    Require(skin.RetainForQueuedGraphics(c, last) && verify(c, 3), "finish the reused input");
    // Execute mutates the stream even if Signal fails. An unversioned block
    // table on retry must not match the earlier ticket by geometry revision.
    const auto revision = p.geometryRevision;
    update(4);
    reject = true;
    const bool ok = submit(failed);
    reject = false;
    Require(!ok && !failed.fence && !skin.InputResource(c), "reject an in-place submit signal");
    update(3);
    p.geometryRevision = revision;
    Require(submit(a, false) && a.uploadedVertices == count && verify(a, 3) && verify(c, 3) &&
            skin.ReleaseWorkingBuffers(), "recovery cannot reuse stale geometry history");
    std::puts("PASS final input borrow, aliases, pending graphics and failed in-place update");
}

enum class Operation { Submit, Full, Compact, Readback, Retain };

void CheckFailure(gpu::Skinning& skin, Operation op, const char* name) {
    constexpr unsigned count = 8192;
    std::vector<gpu::Vertex> vertices(count);
    for (auto& v : vertices) {
        v.type = 5;
        v.normal[1] = 1.f;
        v.position[0] = 7.f;
    }
    std::vector<std::uint64_t> blocks(count / gpu::kVertexBlockSize, 1);
    std::vector<gpu::Bone> bones(1);
    std::vector<gpu::Material> materials(1);
    gpu::Parameters params{};
    params.geometryRevision = params.positionBase = 1;
    gpu::Ticket old;
    const auto submit = [&](gpu::Ticket& t) {
        return skin.Submit(vertices, bones, materials, params, t, nullptr, 0, &blocks);
    };
    Require(submit(old) && skin.Wait(old), "seed an older completed ticket");
    auto* input = skin.InputResource(old);
    auto* output = skin.OutputResource(old);
    Require(input && output, "borrow completed resources");
    // The failed Submit holds a separate buffer seeded from the older ticket.
    params.geometryRevision = 2;
    for (unsigned b : {0u, 2u, 4u, 6u}) {
        blocks[b] = 2;
        vertices[b * gpu::kVertexBlockSize].position[0] = 11.f;
    }
    std::vector<gpu::Output> result(1);
    result.front().position[0] = -1.f;
    std::vector<unsigned char> compact(1, 0x7f);
    auto ticket = old;
    const auto attempt = [&] {
        switch (op) {
        case Operation::Submit: return submit(ticket);
        case Operation::Full: return skin.SubmitAndReadback(vertices, bones, materials, params, result, &ticket);
        case Operation::Compact: return skin.SubmitAndReadbackCompact(vertices, bones, materials, params, 0, compact);
        case Operation::Readback: return skin.Readback(old, result);
        case Operation::Retain: return skin.RetainForQueuedGraphics(old);
        }
        return false;
    };

    Gate gate;
    Require(SUCCEEDED(skin.Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate.fence))) &&
            SUCCEEDED(skin.Queue()->Wait(gate.fence.Get(), 1)), "hold WARP work in flight");
    const auto commands = executed.load();
    const auto failures = refused.load();
    reject = true;
    Require(!attempt() && refused > failures && executed == commands + unsigned(op != Operation::Retain),
            "reject the signal after queue submission");
    if (op == Operation::Submit || op == Operation::Full)
        Require(!ticket.fence, "failed operation published a ticket");
    Require(result.size() == 1 && result.front().position[0] == -1.f &&
            compact.size() == 1 && compact.front() == 0x7f, "failed operation changed CPU output");
    const auto pending = executed.load();
    gpu::Ticket blocked;
    Require(!skin.ReleaseWorkingBuffers() && !submit(blocked) && !blocked.fence &&
            !skin.Readback(old, result) && executed == pending &&
            skin.InputResource(old) == input && skin.OutputResource(old) == output,
            "a missing recovery signal allowed release, execution or ticket eviction");

    // Wait until the worker actually queues the new marker. A delayed worker
    // cannot be mistaken for a working fence wait.
    reject = false;
    const auto signals = accepted.load();
    auto retry = std::async(std::launch::async, [&] {
        return op == Operation::Retain ? skin.ReleaseWorkingBuffers() : attempt();
    });
    const auto limit = std::chrono::steady_clock::now() + 3s;
    while (accepted == signals && std::chrono::steady_clock::now() < limit &&
           retry.wait_for(1ms) == std::future_status::timeout) {}
    const bool waiting = accepted > signals && retry.wait_for(40ms) == std::future_status::timeout &&
                         executed == pending;
    Require(SUCCEEDED(gate.fence->Signal(1)), "release WARP work");
    Require(waiting && retry.wait_for(3s) == std::future_status::ready && retry.get(),
            "recovery must wait for GPU completion before reusing resources");
    if (op == Operation::Retain) {
        Require(!skin.OutputResource(old), "the recovered release left tickets live");
    } else {
        if (op == Operation::Submit || op == Operation::Full)
            Require(ticket.fence && skin.Readback(ticket, result) && result.size() == count &&
                    result[0].position[0] == 11.f && result[1].position[0] == 7.f, "recovered vertex data");
        if (op == Operation::Compact) {
            float first = 0;
            Require(compact.size() == count * 48, "compact readback size");
            std::memcpy(&first, compact.data(), sizeof(first));
            Require(first == 11.f, "recovered compact vertex");
        }
        Require(skin.Readback(old, result) && result.size() == count && result[0].position[0] == 7.f &&
                skin.ReleaseWorkingBuffers(), "older ticket survives the failed submission");
    }
    std::printf("PASS %s signal rejection, blocked reuse and recovery\n", name);
}

// The query heap owns a COM reference to this probe. It can safely outlive
// the test scope if an assertion interrupts recovery.
struct QueryPin final : IUnknown {
    std::atomic<ULONG> refs{1};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid != __uuidof(IUnknown)) return E_NOINTERFACE;
        *result = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto count = --refs;
        if (!count) delete this;
        return count;
    }
};

void CheckRetirement(std::unique_ptr<gpu::Skinning> skin) {
    // The debug layer is already active. Reuse a fully initialized collector
    // so subsequent Initialize calls only poll the retired queue.
    gpu::Skinning collector;
    Require(collector.Initialize(false, gpu::kWarpAdapterId), "initialize a second WARP owner");
    ComPtr<ID3D12QueryHeap> queries;
    const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
    ComPtr<QueryPin> pin;
    pin.Attach(new QueryPin);
    constexpr GUID key{0xb83d1691, 0x5022, 0x46fb, {0xbf, 0x37, 0x52, 0x7d, 0xc8, 0x38, 0xc4, 0x92}};
    Require(SUCCEEDED(skin->Device()->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries))) &&
            SUCCEEDED(queries->SetPrivateDataInterface(key, pin.Get())), "track the timestamp heap lifetime");
    Gate gate;
    ComPtr<ID3D12Fence> tail;
    Require(SUCCEEDED(skin->Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate.fence))) &&
            SUCCEEDED(skin->Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&tail))) &&
            SUCCEEDED(target->Wait(gate.fence.Get(), 1)), "block the retiring queue");
    gpu::Ticket ticket;
    gpu::Vertex vertex{};
    vertex.type = 5;
    reject = true;
    const auto failures = refused.load();
    Require(!skin->Submit({vertex}, {gpu::Bone{}}, {gpu::Material{}}, {}, ticket, queries.Get()) &&
            !ticket.fence && refused > failures, "reject a timestamped submission");
    queries.Reset();
    skin.reset();
    Require(pin->refs > 1 && refused >= failures + 2, "destruction retains untracked timestamp writes");
    gpu::Skinning replacement;
    Require(!replacement.Initialize(false, gpu::kWarpAdapterId) && pin->refs > 1,
            "persistent failure blocks a replacement on the same adapter");
    reject = false;
    const auto signals = accepted.load();
    auto poll = std::async(std::launch::async, [&] {
        for (int i = 0; i < 2; ++i)
            if (!collector.Initialize(false, gpu::kWarpAdapterId) || accepted != signals + 1 || pin->refs <= 1)
                return false;
        return true;
    });
    // Unblock a regressed blocking collector before unwinding its future.
    if (poll.wait_for(3s) != std::future_status::ready) {
        gate.fence->Signal(1);
        throw std::runtime_error("retirement polling blocked on the GPU");
    }
    Require(poll.get(), "collection submits one recovery marker without releasing a pending heap");

    // This marker follows the recovery signal on the original queue. Its
    // completion establishes the ordering without sleeps or polling delays.
    const std::unique_ptr<void, decltype(&CloseHandle)> event(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
    Require(event && SUCCEEDED(target->Signal(tail.Get(), 1)) && SUCCEEDED(gate.fence->Signal(1)) &&
            SUCCEEDED(mikumikustudio::WaitD3D12Fence(collector.Device(), tail.Get(), 1, event.get(), 3000)),
            "observe completion past the retirement marker");
    Require(collector.Initialize(false, gpu::kWarpAdapterId) && pin->refs == 1,
            "collection releases the completed timestamp heap");
    Require(replacement.Initialize(false, gpu::kWarpAdapterId), "reuse the adapter after collection");
    std::puts("PASS deferred WARP destruction retains queries until the recovery marker completes");
}
} // namespace

int main() {
    try {
        auto owner = std::make_unique<gpu::Skinning>();
        auto& skin = *owner;
        if (!skin.Initialize(true, gpu::kWarpAdapterId)) throw std::runtime_error(skin.Error());
        ComPtr<ID3D12InfoQueue> info;
        Require(SUCCEEDED(skin.Device()->QueryInterface(IID_PPV_ARGS(&info))), "WARP debug layer");
        Hooks hooks;
        hooks.Install(skin.Queue(), skin.Device());
        CheckOutputReservation(skin);
        CheckUploadReuse(skin);
        CheckFinalInput(skin);
        CheckFailure(skin, Operation::Submit, "Submit");
        CheckFailure(skin, Operation::Full, "SubmitAndReadback");
        CheckFailure(skin, Operation::Compact, "SubmitAndReadbackCompact");
        CheckFailure(skin, Operation::Readback, "Readback");
        CheckFailure(skin, Operation::Retain, "RetainForQueuedGraphics");
        CheckRetirement(std::move(owner));
        for (UINT64 i = 0; i < info->GetNumStoredMessagesAllowedByRetrievalFilter(); ++i) {
            SIZE_T size = 0;
            Require(SUCCEEDED(info->GetMessage(i, nullptr, &size)), "debug message size");
            std::vector<unsigned char> storage(size);
            auto* msg = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            Require(SUCCEEDED(info->GetMessage(i, msg, &size)), "retrieve debug message");
            Require(msg->Severity > D3D12_MESSAGE_SEVERITY_ERROR, msg->pDescription);
        }
        std::puts("PASS WARP skinning signal recovery without debug layer errors");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        return 1;
    }
}
