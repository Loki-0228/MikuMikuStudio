#include "mikumikustudio/d3d12_skinning.hpp"
#if defined(MMD_ENABLE_DX12) && MMD_ENABLE_DX12
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/d3d12_skinning.hpp"
#include <Windows.h>
#include <winternl.h>
#include "mikumikustudio/graphics_runtime.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <d3dkmthk.h>
#include <wrl/client.h>
#if defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <limits>
#include <optional>
#include <unordered_set>
#include "d3d12_skinning_shader.hpp"
#ifdef MMS_PRECOMPILED_POSITION_UPDATE
#include "d3d12_position_update.hpp"
#endif
#include "d3d12_fence_wait.hpp"

namespace mikumikustudio::gpu {
using Microsoft::WRL::ComPtr;
namespace {
void Check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char message[200]; sprintf_s(message,"%s: HRESULT 0x%08lx",operation,hr);
        throw std::runtime_error(message);
    }
}
D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                  D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after}; return b;
}
// Lossless LUID packing: the high 32 bits come from HighPart, the low 32 bits
// from LowPart.
std::uint64_t AdapterId(const LUID& luid) {
    return (std::uint64_t(static_cast<std::uint32_t>(luid.HighPart))<<32) |
           static_cast<std::uint32_t>(luid.LowPart);
}
constexpr std::uint32_t kThreadsPerGroup=64;
constexpr std::uint32_t GroupCount(std::uint32_t vertices) {
    return (vertices+kThreadsPerGroup-1)/kThreadsPerGroup;
}
void RequireInput(ID3D12PipelineState* pipeline, const std::vector<Vertex>& vertices,
                  const std::vector<Bone>& bones, const std::vector<Material>& materials) {
    if(!pipeline || vertices.empty() || bones.empty() || materials.empty() || vertices.size()>65535u*kThreadsPerGroup)
        throw std::runtime_error("Invalid GPU skinning input or dispatch size");
}
struct Candidate {
    ComPtr<IDXGIAdapter1> adapter;
    std::wstring name;
    std::uint64_t id=0;
    bool integrated=false;
    std::wstring hardwareKey;
    DXGI_ADAPTER_DESC1 description{};
    std::optional<std::array<UINT, 3>> renderAddress;
    bool directRenderAdapter = false;
    std::vector<std::uint64_t> aliases;
};

void QueryRenderAddress(Candidate& candidate, const LUID& luid) {
    const HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi) return;
    static const auto open = reinterpret_cast<decltype(&D3DKMTOpenAdapterFromLuid)>(
        GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"));
    static const auto query = reinterpret_cast<decltype(&D3DKMTQueryAdapterInfo)>(
        GetProcAddress(gdi, "D3DKMTQueryAdapterInfo"));
    static const auto close = reinterpret_cast<decltype(&D3DKMTCloseAdapter)>(
        GetProcAddress(gdi, "D3DKMTCloseAdapter"));
    if (!open || !query || !close) return;

    D3DKMT_OPENADAPTERFROMLUID opened{};
    opened.AdapterLuid = luid;
    if (open(&opened) != 0) return;
    const auto address = [&](KMTQUERYADAPTERINFOTYPE type) -> std::optional<std::array<UINT, 3>> {
        D3DKMT_ADAPTERADDRESS value{};
        D3DKMT_QUERYADAPTERINFO request{opened.hAdapter, type, &value, sizeof(value)};
        if (query(&request) != 0 || value.BusNumber > 255 ||
            value.DeviceNumber > 31 || value.FunctionNumber > 7 ||
            !(value.BusNumber || value.DeviceNumber || value.FunctionNumber)) return {};
        return {{value.BusNumber, value.DeviceNumber, value.FunctionNumber}};
    };
    const auto localAddress = address(KMTQAITYPE_ADAPTERADDRESS);
    candidate.renderAddress = address(KMTQAITYPE_ADAPTERADDRESS_RENDER);
    if (!candidate.renderAddress) candidate.renderAddress = localAddress;
    candidate.directRenderAdapter = localAddress && localAddress == candidate.renderAddress;
    D3DKMT_CLOSEADAPTER closing{opened.hAdapter};
    close(&closing);
}

bool SamePhysicalGpu(const Candidate& a, const Candidate& b) {
    return a.renderAddress && a.renderAddress == b.renderAddress &&
        a.description.VendorId == b.description.VendorId &&
        a.description.DeviceId == b.description.DeviceId &&
        a.description.SubSysId == b.description.SubSysId &&
        a.description.Revision == b.description.Revision &&
        a.integrated == b.integrated;
}

void MergeDisplayAliases(std::vector<Candidate>& candidates) {
    // Resolve an indirect display adapter to a unique render device. Keep
    // distinct direct devices, even when their model and PCI address agree.
    for (auto& candidate : candidates) {
        if (candidate.directRenderAdapter || !candidate.renderAddress) continue;
        Candidate* direct = nullptr;
        for (auto& item : candidates) {
            if (!item.directRenderAdapter || !SamePhysicalGpu(item, candidate)) continue;
            if (direct) {
                direct = nullptr;
                break;
            }
            direct = &item;
        }
        if (!direct) continue;
        direct->aliases.push_back(candidate.id);
        direct->aliases.insert(direct->aliases.end(), candidate.aliases.begin(), candidate.aliases.end());
        candidate.id = 0;
    }
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
        [](const Candidate& candidate) { return candidate.id == 0; }), candidates.end());
}
// Hardware D3D12 feature level 11_0 adapters, with software and remote adapters
// excluded. Collected in DXGI high-performance order, then stably partitioned so
// discrete adapters precede integrated ones. The split comes from the D3D12 UMA
// architecture flag, never from vendor names or memory sizes.
std::vector<Candidate> EnumerateCandidates(bool mergePhysicalAliases) {
    ComPtr<IDXGIFactory1> factory;
    if(FAILED(graphics_runtime::CreateFactory2(0,IID_PPV_ARGS(&factory))))
        Check(graphics_runtime::CreateFactory1(IID_PPV_ARGS(&factory)),"CreateDXGIFactory1");
    // IDXGIFactory6 (high-performance ordering) is absent on older runtimes; the
    // enumeration then falls back to IDXGIFactory1 order.
    ComPtr<IDXGIFactory6> factory6;
    if(FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory6)))) factory6.Reset();
    std::vector<Candidate> discrete,integrated;
    std::unordered_set<std::uint64_t> seen;
    for(UINT index=0;;++index) {
        ComPtr<IDXGIAdapter1> adapter;
        HRESULT hr=factory6
            ? factory6->EnumAdapterByGpuPreference(index,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                   IID_PPV_ARGS(&adapter))
            : factory->EnumAdapters1(index,adapter.GetAddressOf());
        if(hr==DXGI_ERROR_NOT_FOUND) break;
        Check(hr,"Enumerate DXGI adapter");
        DXGI_ADAPTER_DESC1 desc{};
        if(FAILED(adapter->GetDesc1(&desc))) continue;
        if(desc.Flags&(DXGI_ADAPTER_FLAG_SOFTWARE|DXGI_ADAPTER_FLAG_REMOTE)) continue;
        ComPtr<ID3D12Device> probe;
        if(FAILED(graphics_runtime::CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&probe)))) continue;
        D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
        // Do not mislabel an adapter when the driver cannot report its type.
        if(FAILED(probe->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE,&architecture,
                                             static_cast<UINT>(sizeof(architecture))))) continue;
        Candidate candidate;
        candidate.adapter=adapter;
        candidate.name=desc.Description;
        candidate.description=desc;
        LARGE_INTEGER driver{};
        adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice),&driver);
        candidate.hardwareKey=std::to_wstring(desc.VendorId)+L"/"+std::to_wstring(desc.DeviceId)+L"/"+
            std::to_wstring(desc.SubSysId)+L"/"+std::to_wstring(desc.Revision)+L"/"+
            std::to_wstring(desc.DedicatedVideoMemory)+L"/"+std::to_wstring(driver.QuadPart);
        const LUID renderLuid = probe->GetAdapterLuid();
        candidate.id=AdapterId(renderLuid);
        if(!candidate.id || !seen.insert(candidate.id).second) continue;
        const auto enumeratedId = AdapterId(desc.AdapterLuid);
        if (enumeratedId && enumeratedId != candidate.id) candidate.aliases.push_back(enumeratedId);
        candidate.integrated=architecture.UMA!=FALSE;
        auto& group = candidate.integrated ? integrated : discrete;
        if (mergePhysicalAliases) QueryRenderAddress(candidate, renderLuid);
        group.push_back(std::move(candidate));
    }
    discrete.insert(discrete.end(),std::make_move_iterator(integrated.begin()),
                    std::make_move_iterator(integrated.end()));
    if (mergePhysicalAliases) MergeDisplayAliases(discrete);
    return discrete;
}
}
struct Skinning::Impl {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12PipelineState> packPipeline, positionPipeline, viewEdgePipeline;
    bool triedPositionPipeline=false;
    HANDLE event=nullptr;
    std::uint64_t nextFence=0;
    // A failed Signal cannot retract work already submitted. Until a later
    // marker covers the entire queue, even a different slot may still be read.
    enum class Recovery { None, NeedsSignal, Waiting };
    Recovery recovery=Recovery::None;
    ComPtr<ID3D12QueryHeap> pendingQueries;
    Impl* retiredNext=nullptr;
    static inline std::atomic<Impl*> retired{nullptr};
    // Readback and graphics retention also signal the fence. Only a new
    // skinning dispatch may advance the ring or consume a history slot.
    unsigned nextSlot=0;
    std::string error;
    std::wstring adapter;
    std::uint64_t adapterId=0;
    struct VertexStream {
        ComPtr<ID3D12Resource> vertices;
        // Tracks the bytes in this allocation, independent of ticket slots.
        std::vector<std::uint64_t> blocks;
        std::uint64_t positionBase=0, tailRevision=0;
        std::uint32_t positionPrefix=0, count=0;
        std::size_t materialCount=0;
        // Smallest table already validated for this position-only prefix.
        std::size_t prefixMaterials=0;
        bool ready=false;
    };
    struct Frame {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> commands;
        ComPtr<ID3D12Resource> bones,materials,output,readback,packed;
        ComPtr<ID3D12Resource> vertexUpload;
        // A previous ticket may expire before this slot's copy has finished.
        ComPtr<ID3D12Resource> seedSource;
        bool packedReady=false;
        VertexStream storage;
        VertexStream* input=nullptr;
        std::uint64_t geometryRevision=0;
        std::uint32_t uploadedVertices=0;
        std::uint64_t waitFence=0,generation=0,finalInputFence=0;
        std::uint32_t vertexCount=0;
        // The shared input stream may subsequently be validated for a
        // different material table. Preserve the count for this submission.
        std::size_t materialCount=0;
        bool outputReady=false;
        // Keep the serial across ReleaseWorkingBuffers, even if the GPU reuses an address.
        std::uint64_t outputAllocation=0;
    };
    std::array<Frame,Skinning::slotCount> frames;
    // The replacing slot has already passed its graphics fence. Other
    // tickets may share an input across many ring wraps. Each must have
    // returned its borrow and finished its last GPU read before a write.
    VertexStream& FreeStream(const Frame& replacing, std::size_t count, VertexStream* latest) {
        std::optional<std::uint64_t> completed;
        const auto available = [&](const VertexStream& stream) {
            for (const auto& f:frames) {
                if (&f==&replacing || !f.generation || f.input!=&stream) continue;
                if (!f.finalInputFence) return false;
                if (!completed) completed=fence->GetCompletedValue();
                if (*completed==UINT64_MAX || f.finalInputFence>*completed) return false;
            }
            return true;
        };
        // Prefer the most recent block revisions over a stale same-size stream.
        if (latest && latest->count==count && available(*latest)) return *latest;
        VertexStream* free=nullptr;
        for (auto& owner:frames) {
            if (!available(owner.storage)) continue;
            if (owner.storage.count==count) return owner.storage;
            if (!free) free=&owner.storage;
        }
        if (free) return *free;
        throw std::logic_error("No free skinning input");
    }
    struct VertexCopy { std::uint32_t first, count; };
    std::vector<VertexCopy> copies, positionCopies;
    std::uint32_t positionRecords=0, uploadBytes=0;
    // Compare against the destination's last successful submission. A free
    // stream may have missed several edits, including non-adjacent ones.
    void PlanCopies(const VertexStream& input, std::uint32_t count,
                    const std::vector<std::uint64_t>* blocks) {
        if (!blocks || !input.ready || !input.count ||
            input.blocks.size()!=(input.count+kVertexBlockSize-1)/kVertexBlockSize ||
            (count>input.count && input.vertices->GetDesc().Width<count*sizeof(Vertex))) {
            copies.push_back({0,count});
            return;
        }
        // A resize can reuse whole blocks in the common prefix. Never
        // trust a revision for a block whose valid extent has changed.
        const auto comparable=count==input.count ? blocks->size() :
            (std::min)(count,input.count)/kVertexBlockSize;
        const auto changed=[&](std::uint32_t i) {
            return i>=comparable || (*blocks)[i]!=input.blocks[i];
        };
        for (std::uint32_t i=0;i<blocks->size();) {
            if (!changed(i)) { ++i; continue; }
            const auto first=i*kVertexBlockSize;
            do { ++i; } while (i<blocks->size() && changed(i));
            copies.push_back({first,(std::min)(count,i*kVertexBlockSize)-first});
        }
    }
    // Separate position-only spans from complete vertex copies. The
    // position spans are checked as their upload records are written.
    std::uint32_t PlanPositions(const VertexStream& input, std::uint32_t count, const Parameters& p) {
        positionCopies.clear();
        if (copies.size()<4 || !input.ready || !p.positionBase || p.positionBase!=input.positionBase ||
            p.positionPrefix!=input.positionPrefix || p.positionPrefix>count || p.positionPrefix>input.count)
            return 0;
        // Stable tails keep the ordinary scatter path even for the block
        // straddling the boundary. A changed tail needs every field there.
        const bool whole=count==input.count && (!p.positionPrefix || p.positionPrefix==count ||
            (p.tailRevision && p.tailRevision==input.tailRevision));
        const auto limit=whole ? count : p.positionPrefix/kVertexBlockSize*kVertexBlockSize;
        if (copies[3].first>=limit ||
            !(input.vertices->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
            !PreparePositionPipeline()) return 0;

        std::uint32_t vertices=0;
        std::size_t remaining=0;
        for (auto span:copies) {
            if (span.first<limit) {
                const auto length=(std::min)(span.count,limit-span.first);
                positionCopies.push_back({span.first,length});
                vertices+=length;
                span.first+=length;
                span.count-=length;
            }
            if (span.count) copies[remaining++]=span;
        }
        copies.resize(remaining);
        return vertices;
    }
    ~Impl() {Reset();}
    HRESULT Signal() noexcept {
        // Reserve a distinct value even if the driver rejects the signal.
        const auto result=queue->Signal(fence.Get(),++nextFence);
        if (FAILED(result)) recovery=Recovery::NeedsSignal;
        return result;
    }
    HRESULT Drain(bool poll) noexcept {
        if (!nextFence) return S_OK;
        if (recovery==Recovery::NeedsSignal) {
            const auto result=Signal();
            if (FAILED(result)) return result;
            recovery=Recovery::Waiting;
        }
        if (poll) {
            const auto completed=fence->GetCompletedValue();
            if (completed==UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
            if (completed<nextFence) return E_PENDING;
        } else {
            const auto result=WaitD3D12Fence(device.Get(),fence.Get(),nextFence,event,10000);
            if (FAILED(result)) return result;
        }
        recovery=Recovery::None;
        pendingQueries.Reset();
        return S_OK;
    }
    void Wait(std::uint64_t value) {
        if (recovery!=Recovery::None) {
            Check(Drain(false),"recover skinning queue");
            return; // the new marker also covers value
        }
        Check(WaitD3D12Fence(device.Get(), fence.Get(), value, event, 10000), "D3D12 skinning fence");
    }
    // Destruction must not release resources on a timeout or a second
    // signal failure. Retry without blocking when another device starts.
    bool CanRelease(bool poll) noexcept {
        return SUCCEEDED(Drain(poll)) || FAILED(device->GetDeviceRemovedReason());
    }
    void DeferRelease() noexcept {
        retiredNext=retired.load();
        while (!retired.compare_exchange_weak(retiredNext,this)) {}
    }
    static bool CollectRetired(std::uint64_t adapter) noexcept {
        bool available=true;
        for (auto* item=retired.exchange(nullptr);item;) {
            auto* next=item->retiredNext;
            if (item->CanRelease(true)) delete item;
            else {
                if (item->adapterId==adapter) available=false;
                item->DeferRelease();
            }
            item=next;
        }
        return available;
    }
    // Releases everything a partial initialisation may have created, so a failed
    // attempt cannot pollute the next Initialize call.
    void Reset() {
        // Only partial initialization and a safely retired instance reach here.
        pendingQueries.Reset();
        recovery=Recovery::None;
        for(auto& f:frames) {
            f.allocator.Reset(); f.commands.Reset();
            f.seedSource.Reset();
            f.storage={}; f.input=nullptr; f.vertexUpload.Reset(); f.bones.Reset();
            f.materials.Reset(); f.output.Reset(); f.readback.Reset(); f.packed.Reset(); f.packedReady=false;
            f.geometryRevision=0; f.uploadedVertices=0;
            f.waitFence=0; f.generation=0; f.finalInputFence=0; f.vertexCount=0; f.outputReady=false;
        }
        positionPipeline.Reset(); triedPositionPipeline=false;
        viewEdgePipeline.Reset();
        packPipeline.Reset(); pipeline.Reset(); root.Reset(); fence.Reset(); queue.Reset(); device.Reset();
        if(event) {CloseHandle(event); event=nullptr;}
        nextFence=0; nextSlot=0; adapterId=0; adapter.clear();
    }
    static std::uint64_t BufferWidth(std::uint64_t bytes) {
        return (bytes+65535)&~std::uint64_t(65535);
    }
    bool Buffer(ComPtr<ID3D12Resource>& resource,std::uint64_t bytes,D3D12_HEAP_TYPE heap,
                D3D12_RESOURCE_STATES state,D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE,
                std::uint64_t reserveBytes=0) {
        if(resource && resource->GetDesc().Width>=bytes) return false;
        resource.Reset();
        D3D12_HEAP_PROPERTIES properties{}; properties.Type=heap;
        D3D12_RESOURCE_DESC desc{}; desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        const auto required=BufferWidth(bytes);
        desc.Width=(std::max)(required,BufferWidth(reserveBytes)); desc.Height=1;
        desc.DepthOrArraySize=1; desc.MipLevels=1; desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags=flags;
        const auto allocate=[&] {
            return device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,state,
                nullptr,IID_PPV_ARGS(&resource));
        };
        auto result=allocate();
        if (result==E_OUTOFMEMORY && desc.Width>required) {
            desc.Width=required;
            result=allocate();
        }
        Check(result,"CreateCommittedResource");
        return true;
    }
    // Only the skinning submission reads this staging buffer. Later graphics
    // retain the default-heap input, so generation suffices even if waitFence
    // has advanced. Wait() has already handled any missing queue signal.
    void PrepareVertexUpload(Frame& frame, std::uint64_t bytes) {
        if (frame.vertexUpload && frame.vertexUpload->GetDesc().Width>=bytes) return;
        const auto completed=fence->GetCompletedValue();
        if (completed!=UINT64_MAX) {
            for (auto& donor:frames) {
                if (&donor==&frame || donor.generation>completed || !donor.vertexUpload ||
                    donor.vertexUpload->GetDesc().Width<bytes) continue;
                frame.vertexUpload.Swap(donor.vertexUpload);
                return;
            }
        }
        Buffer(frame.vertexUpload,bytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    }
    template<class T> void Upload(ComPtr<ID3D12Resource>& resource,const std::vector<T>& data) {
        const auto bytes=data.size()*sizeof(T);
        Buffer(resource,bytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped=nullptr; D3D12_RANGE noRead{0,0};
        Check(resource->Map(0,&noRead,&mapped),"Map upload");
        std::memcpy(mapped,data.data(),bytes);
        D3D12_RANGE written{0,bytes}; resource->Unmap(0,&written);
    }
    void Execute(Frame& frame) {
        Check(frame.commands->Close(),"Close commands");
        ID3D12CommandList* lists[]={frame.commands.Get()};
        queue->ExecuteCommandLists(1,lists);
    }
    std::uint64_t Track(Frame& frame, ID3D12QueryHeap* queries=nullptr) {
        const auto result=Signal();
        if (FAILED(result)) {
            if (queries) pendingQueries=queries;
            Check(result,"skinning queue Signal");
        }
        frame.waitFence=nextFence;
        return nextFence;
    }
    Ticket SubmitFrame(Frame& frame, std::uint32_t count, ID3D12QueryHeap* queries=nullptr, bool packed=false) {
        Execute(frame);
        // The transitions were submitted even if Track fails. Once the
        // recovery marker completes these are the actual resource states.
        frame.outputReady=true;
        frame.input->ready=true;
        frame.input->count=count;
        if (packed) frame.packedReady=true;
        frame.generation=Track(frame,queries);
        frame.vertexCount=count;
        const Ticket ticket{frame.generation,nextSlot,count,frame.uploadedVertices,
                            static_cast<std::uint32_t>(copies.size()),
                            uploadBytes,positionRecords ? 1u : 0u,
                            frame.seedSource ? std::uint32_t(count*sizeof(Vertex)) : 0u};
        if (++nextSlot == frames.size()) nextSlot=0;
        return ticket;
    }
    // Each record contains the absolute first vertex and one block of xyz
    // triples. Only the final record may be short.
    // Integer loads preserve float bits. Reuse the skinning root signature.
    bool PreparePositionPipeline() {
        if (triedPositionPipeline) return positionPipeline!=nullptr;
        triedPositionPipeline=true;
        static_assert(kVertexBlockSize==32 && sizeof(Vertex)==192 && offsetof(Vertex,position)==0);
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature=root.Get();
#ifdef MMS_PRECOMPILED_POSITION_UPDATE
        pso.CS={kPositionUpdate,sizeof(kPositionUpdate)};
#else
        ComPtr<ID3DBlob> shader;
        if (FAILED(graphics_runtime::Compile(kPositionUpdateSource,sizeof(kPositionUpdateSource)-1,
            "skinning_position_update",nullptr,nullptr,"main","cs_5_1",D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0,&shader,nullptr))) return false;
        pso.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
#endif
        return SUCCEEDED(device->CreateComputePipelineState(&pso,IID_PPV_ARGS(&positionPipeline)));
    }
    static bool InvalidVertex(const Vertex& v, std::size_t materialCount) noexcept {
        return (v.type>5 && (v.type<0x100 || v.type>0x104)) || v.material>=materialCount;
    }
    bool WritePositions(unsigned char* out,const Vertex* vertices,std::size_t materialCount) const noexcept {
        for (const auto span:positionCopies) {
            const auto end=span.first+span.count;
            for (auto first=span.first;first<end;first+=kVertexBlockSize) {
                std::memcpy(out,&first,sizeof(first));
                out+=sizeof(first);
                const auto last=(std::min)(end,first+kVertexBlockSize);
                for (auto i=first;i<last;++i) {
#if defined(_M_X64) || defined(_M_IX86)
                    // Read ahead within this dirty span. Each source vertex spans three cache lines.
                    constexpr unsigned ahead=24;
                    if (i+ahead<end)
                        _mm_prefetch(reinterpret_cast<const char*>(&vertices[i+ahead]),_MM_HINT_T0);
#endif
                    const auto& v=vertices[i];
                    if (InvalidVertex(v,materialCount)) return false;
                    std::memcpy(out,v.position,sizeof(Vertex::position));
                    out+=sizeof(Vertex::position);
                }
            }
        }
        return true;
    }
    void PreparePackPipeline() {
        if(packPipeline) return;
        // Integer copies preserve NaNs, signed zero and every output bit.
        static constexpr char source[]=R"(
ByteAddressBuffer source : register(t0);
RWByteAddressBuffer packed : register(u0);
cbuffer Parameters : register(b0) { uint count, bodyBytes; };
[numthreads(64,1,1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if(tid.x>=count) return;
    uint inputOffset=tid.x*112, outputOffset=tid.x*(bodyBytes+16);
    for(uint offset=0;offset<bodyBytes;offset+=16)
        packed.Store4(outputOffset+offset,source.Load4(inputOffset+offset));
    packed.Store4(outputOffset+bodyBytes,source.Load4(inputOffset+96));
})";
        ComPtr<ID3DBlob> shader,errors;
        const auto hr=graphics_runtime::Compile(source,sizeof(source)-1,"skinning_readback_pack",
            nullptr,nullptr,"main","cs_5_1",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&shader,&errors);
        if(FAILED(hr) && errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
        Check(hr,"compile readback packing");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};pso.pRootSignature=root.Get();
        pso.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
        Check(device->CreateComputePipelineState(&pso,IID_PPV_ARGS(&packPipeline)),"Create packing pipeline");
    }
    void CreateSkinningPipeline(ComPtr<ID3D12PipelineState>& target, const D3D_SHADER_MACRO* defines=nullptr) {
        ComPtr<ID3DBlob> shader,errors;
        HRESULT compile=graphics_runtime::Compile(kSkinningShader,sizeof(kSkinningShader)-1,"d3d12_skinning.hlsl",
            defines,nullptr,"main","cs_5_1",D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_IEEE_STRICTNESS,0,&shader,&errors);
        if(FAILED(compile) && errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
        Check(compile,"compile compute shader");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{}; pso.pRootSignature=root.Get();
        pso.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
        Check(device->CreateComputePipelineState(&pso,IID_PPV_ARGS(&target)),"CreateComputePipelineState");
    }
    // Builds the device and the shared objects on one adapter; throws on failure.
    void Setup(IDXGIAdapter1* selected) {
        Check(graphics_runtime::CreateDevice(selected,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"D3D12CreateDevice");
        D3D12_COMMAND_QUEUE_DESC desc{};
        Check(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)),"CreateCommandQueue");
        Check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"CreateFence");
        event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event) throw std::runtime_error("CreateEvent failed");
        D3D12_ROOT_PARAMETER parameters[5]{};
        for(unsigned i=0;i<3;++i) { parameters[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV; parameters[i].Descriptor.ShaderRegister=i; }
        parameters[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[4].Constants.Num32BitValues=14;
        D3D12_ROOT_SIGNATURE_DESC rootDesc{}; rootDesc.NumParameters=5; rootDesc.pParameters=parameters;
        ComPtr<ID3DBlob> rootCode,errors;
        Check(graphics_runtime::SerializeRootSignature(&rootDesc,D3D_ROOT_SIGNATURE_VERSION_1,&rootCode,&errors),"serialize root");
        Check(device->CreateRootSignature(0,rootCode->GetBufferPointer(),rootCode->GetBufferSize(),
            IID_PPV_ARGS(&root)),"CreateRootSignature");
        CreateSkinningPipeline(pipeline);
        for(auto& f:frames) {
            Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&f.allocator)),"CreateCommandAllocator");
            Check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,f.allocator.Get(),pipeline.Get(),
                IID_PPV_ARGS(&f.commands)),"CreateCommandList");
            Check(f.commands->Close(),"initial Close");
        }
    }
    // Records the uploads and the skinning dispatch for input that passed
    // RequireInput. On return the output resource holds fresh results in the
    // unordered-access state; returns the vertex count.
    std::uint32_t RecordCompute(Frame& f,const std::vector<Vertex>& vertices,
                                const std::vector<Bone>& bones,const std::vector<Material>& materials,
                                Parameters p, ID3D12QueryHeap* timestamps = nullptr, unsigned firstTimestamp = 0,
                                const std::vector<std::uint64_t>* blocks = nullptr, unsigned dispatchTimestamp = ~0u) {
        const auto count=static_cast<std::uint32_t>(vertices.size());
        const auto& previous=frames[(nextSlot+frames.size()-1)%frames.size()];
        // A retained table has already passed the nonzero revision check.
        // Compare its contents even when the caller reuses the vector and geometry ID.
        const bool wrongSize=blocks && blocks->size()!=(count+kVertexBlockSize-1)/kVertexBlockSize;
        const bool reuse=previous.generation && previous.input && p.geometryRevision && !wrongSize &&
            count==previous.vertexCount && (blocks ? *blocks==previous.input->blocks :
                p.geometryRevision==previous.geometryRevision);
        if (!p.geometryRevision || wrongSize ||
            (!reuse && blocks && std::find(blocks->begin(),blocks->end(),0)!=blocks->end()))
            blocks=nullptr;
        auto& input=reuse ? *previous.input : FreeStream(f,count,previous.input);
        copies.clear();
        // Static frames can share one stream for many ring wraps. On the
        // first sparse edits, seed an empty stream on the same direct queue.
        // Keep small or dense edits on the single full-upload path.
        const VertexStream* seed=nullptr;
        if (!reuse && !input.vertices && blocks && previous.generation && previous.input &&
            previous.input->count==count && previous.input->blocks.size()==blocks->size() &&
            vertices.size()*sizeof(Vertex)>=1024u*1024u) {
            PlanCopies(*previous.input,count,blocks);
            std::uint32_t dirty=0;
            for (auto span:copies) dirty+=span.count;
            if (dirty && dirty<=count/4) seed=previous.input;
            else copies.clear();
        }
        if (!reuse && !seed) PlanCopies(input,count,blocks);
        const auto& base=seed ? *seed : input;

#ifdef MMS_PRECOMPILED_POSITION_UPDATE
        // Prepare the scatter PSO on initial upload. Four nonadjacent runs need at
        // least seven blocks. Keep runtime shader compilation demand-driven.
        if (!triedPositionPipeline && blocks && p.positionBase && p.positionPrefix && p.positionPrefix<=count &&
            count>6*kVertexBlockSize && !base.ready)
            PreparePositionPipeline();
#endif
        const auto positions=PlanPositions(base,count,p);
        positionRecords=(positions+kVertexBlockSize-1)/kVertexBlockSize;
        uploadBytes=0;

        const auto validate=[&](VertexCopy span) {
            for (auto i=span.first;i<span.first+span.count;++i) {
                const auto& v=vertices[i];
                if (InvalidVertex(v,materials.size()))
                    throw std::runtime_error("Unsupported skinning type or invalid material");
            }
        };
        // A smaller table can invalidate a clean block. A stable model prefix keeps all
        // material indices, so a previously validated smaller table still covers it.
        const bool samePrefix=blocks && p.positionBase && p.positionBase==base.positionBase &&
            p.positionPrefix && p.positionPrefix==base.positionPrefix &&
            p.positionPrefix<=count && p.positionPrefix<=base.count;
        const bool shrinking=materials.size()<base.materialCount;
        if (shrinking && (!samePrefix || materials.size()<base.prefixMaterials)) {
            validate({0,count});
        } else {
            for (auto span:copies) validate(span);
            if (shrinking) validate({p.positionPrefix,count-p.positionPrefix});
        }

        // Only the upload scratch buffer may change until all positions pass validation.
        // Full vertices start at offset zero. The position records that
        // follow are naturally aligned for the raw buffer root descriptor.
        std::uint32_t copyBytes=0, uploaded=positions;
        if (positions || !copies.empty()) {
            for (auto span:copies) uploaded+=span.count;
            copyBytes=static_cast<std::uint32_t>(sizeof(Vertex)*(uploaded-positions));
            uploadBytes=copyBytes+static_cast<std::uint32_t>(sizeof(Vertex::position)*positions+
                                                            sizeof(std::uint32_t)*positionRecords);
            PrepareVertexUpload(f,uploadBytes);
            void* mapped=nullptr;
            D3D12_RANGE noRead{0,0}, written{0,uploadBytes};
            Check(f.vertexUpload->Map(0,&noRead,&mapped),"Map vertex upload");
            auto* out=static_cast<unsigned char*>(mapped);
            for (auto span:copies) {
                const auto size=span.count*sizeof(Vertex);
                std::memcpy(out,vertices.data()+span.first,size);
                out+=size;
            }
            const bool valid=!positions || WritePositions(out,vertices.data(),materials.size());
            f.vertexUpload->Unmap(0,&written);
            if (!valid) throw std::runtime_error("Unsupported skinning type or invalid material");
        }

        // Staging is complete and valid. Retire old aliases before changing the
        // destination, even if Execute succeeds and the following Signal fails.
        if (!reuse) {
            for (auto& old:frames) if (old.input==&input) old.input=nullptr;
        }
        f.generation=0;
        f.finalInputFence=0;
        f.input=&input;
        f.materialCount=materials.size();
        f.seedSource=seed ? seed->vertices.Get() : nullptr;
        f.uploadedVertices=uploaded;
        f.geometryRevision=p.geometryRevision;
        input.prefixMaterials=samePrefix ? (std::min)(materials.size(),base.prefixMaterials) : materials.size();
        input.materialCount=materials.size();
        input.positionBase=blocks ? p.positionBase : 0;
        input.positionPrefix=blocks ? p.positionPrefix : 0;
        input.tailRevision=blocks ? p.tailRevision : 0;
        // A shrink to a clean block boundary has no bytes to copy, but
        // must still retire the removed tail before the stream grows again.
        if (!reuse && (uploaded || count!=input.count)) {
            input.count=0;
            if (blocks) input.blocks=*blocks;
            else input.blocks.clear();
        }
        if (uploaded) {
            // A stream previously used for ordinary uploads may lack UAV
            // support. Only replace it when the upload covers all vertices.
            if (input.positionBase && f.uploadedVertices==count && input.vertices &&
                !(input.vertices->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
                input.vertices.Reset();
            if(Buffer(input.vertices,vertices.size()*sizeof(Vertex),D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_COPY_DEST, input.positionBase ?
                      D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE)) input.ready=false;
        }
        Upload(f.bones,bones); Upload(f.materials,materials);
        // Match the rounded input capacity when allocating a new output. This lets a
        // small accessory tail grow across an output page for at most 64 KiB per slot.
        const auto capacity=blocks && p.positionPrefix && p.positionPrefix<=count ?
            BufferWidth(vertices.size()*sizeof(Vertex))/sizeof(Vertex) : count;
        if (Buffer(f.output,vertices.size()*sizeof(Output),D3D12_HEAP_TYPE_DEFAULT,
                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                   capacity*sizeof(Output))) {
            f.outputReady=false;
            ++f.outputAllocation;
        }
        Check(f.allocator->Reset(),"Reset allocator");
        Check(f.commands->Reset(f.allocator.Get(),pipeline.Get()),"Reset list");
        if (timestamps) f.commands->EndQuery(timestamps, D3D12_QUERY_TYPE_TIMESTAMP, firstTimestamp);
        f.commands->SetComputeRootSignature(root.Get());
        if (seed) {
            // The fresh destination starts in COPY_DEST. Restore the source
            // before later commands can borrow an older ticket's input.
            auto b=Transition(f.seedSource.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                              D3D12_RESOURCE_STATE_COPY_SOURCE);
            f.commands->ResourceBarrier(1,&b);
            f.commands->CopyBufferRegion(input.vertices.Get(),0,f.seedSource.Get(),0,vertices.size()*sizeof(Vertex));
            std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
            f.commands->ResourceBarrier(1,&b);
        }
        if (!copies.empty()) {
            if(input.ready) {
                auto b=Transition(input.vertices.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
                f.commands->ResourceBarrier(1,&b);
            }
            UINT64 offset=0;
            for (auto span:copies) {
                const auto bytes=span.count*sizeof(Vertex);
                f.commands->CopyBufferRegion(input.vertices.Get(),span.first*sizeof(Vertex),f.vertexUpload.Get(),offset,bytes);
                offset+=bytes;
            }
        }
        if (positions) {
            auto b=Transition(input.vertices.Get(),(copyBytes || seed) ? D3D12_RESOURCE_STATE_COPY_DEST :
                              D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            f.commands->ResourceBarrier(1,&b);
            f.commands->SetPipelineState(positionPipeline.Get());
            f.commands->SetComputeRootShaderResourceView(0,f.vertexUpload->GetGPUVirtualAddress()+copyBytes);
            f.commands->SetComputeRootUnorderedAccessView(3,input.vertices->GetGPUVirtualAddress());
            // Two records per group keep the same maximum dispatch size as skinning.
            f.commands->SetComputeRoot32BitConstant(4,positions,0);
            f.commands->Dispatch(GroupCount(positions),1,1);
            f.commands->SetPipelineState(pipeline.Get());
        }
        if (positions || copyBytes) {
            auto b=Transition(input.vertices.Get(),positions ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS :
                              D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            f.commands->ResourceBarrier(1,&b);
        }
        if(f.outputReady) {
            auto b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            f.commands->ResourceBarrier(1,&b);
        }
        f.commands->SetComputeRootShaderResourceView(0,input.vertices->GetGPUVirtualAddress());
        f.commands->SetComputeRootShaderResourceView(1,f.bones->GetGPUVirtualAddress());
        f.commands->SetComputeRootShaderResourceView(2,f.materials->GetGPUVirtualAddress());
        f.commands->SetComputeRootUnorderedAccessView(3,f.output->GetGPUVirtualAddress());
        struct Constants {
            UINT vertices,bones,materials;float distance;
            UINT opaque,pmd,perVertex,perVertexCamera;
            float cameraX,cameraY,cameraZ,edgeFovFactor;
            UINT omitAdditionalUv,smoothOutline;
        } constants{
            UINT(vertices.size()),UINT(bones.size()),UINT(materials.size()),p.edgeDistance,
            p.opaqueEdge?1u:0u,p.pmd?1u:0u,p.perVertex?1u:0u,p.perVertexCamera?1u:0u,
            p.cameraPosition[0],p.cameraPosition[1],p.cameraPosition[2],p.edgeFovFactor,
            p.omitAdditionalUv?1u:0u,p.smoothOutline?1u:0u};
        // HLSL float3 must start on the third 16-byte row, not at byte 28.
        static_assert(sizeof(Constants) == 56 && offsetof(Constants, perVertexCamera) == 28 &&
                      offsetof(Constants, cameraX) == 32 && offsetof(Constants, edgeFovFactor) == 44 &&
                      offsetof(Constants, omitAdditionalUv) == 48 && offsetof(Constants, smoothOutline) == 52);
        f.commands->SetComputeRoot32BitConstants(4,sizeof(Constants)/sizeof(UINT),&constants,0);
        const bool profileDispatch = timestamps && dispatchTimestamp != ~0u;
        if (profileDispatch) f.commands->EndQuery(timestamps, D3D12_QUERY_TYPE_TIMESTAMP, dispatchTimestamp);
        f.commands->Dispatch(GroupCount(constants.vertices),1,1);
        if (profileDispatch) f.commands->EndQuery(timestamps, D3D12_QUERY_TYPE_TIMESTAMP, dispatchTimestamp + 1);
        return constants.vertices;
    }
};
Skinning::Skinning():impl(std::make_unique<Impl>()){}
Skinning::~Skinning() {
    if (!impl->CanRelease(false)) impl.release()->DeferRelease();
}
const char* Skinning::Error() const{return impl->error.c_str();}
const wchar_t* Skinning::AdapterName() const{return impl->adapter.c_str();}
ID3D12Device* Skinning::Device() const{return impl->device.Get();}
ID3D12CommandQueue* Skinning::Queue() const{return impl->queue.Get();}
std::vector<Adapter> EnumerateAdapters() {
    std::vector<Adapter> result;
    for(auto& candidate:EnumerateCandidates(true)) {
        Adapter adapter;
        adapter.id=candidate.id;
        adapter.name=std::move(candidate.name);
        adapter.integrated=candidate.integrated;
        adapter.hardwareKey=std::move(candidate.hardwareKey);
        adapter.vendorId=candidate.description.VendorId;
        adapter.deviceId=candidate.description.DeviceId;
        adapter.subsystemId=candidate.description.SubSysId;
        adapter.revision=candidate.description.Revision;
        adapter.aliases=std::move(candidate.aliases);
        result.push_back(std::move(adapter));
    }
    return result;
}
bool Skinning::Initialize(bool debug,std::uint64_t adapterId) {
    auto& s=*impl;
    try {
        if(s.pipeline) {
            Impl::CollectRetired(s.adapterId);
            if(adapterId && adapterId!=s.adapterId) {
                s.error="Skinning already initialized on a different adapter";
                return false;
            }
            return true;
        }
        // A persistent fault must not accumulate replacement devices on
        // this adapter. Automatic selection can still try other adapters.
        if (adapterId && !Impl::CollectRetired(adapterId))
            throw std::runtime_error("Previous skinning submission still pending");
        s.error.clear();
        // The debug layer has to be on before the first device is created.
        if(debug) {
            ComPtr<ID3D12Debug> layer;
            Check(graphics_runtime::GetDebugInterface(IID_PPV_ARGS(&layer)),"D3D12 debug layer");
            layer->EnableDebugLayer();
        }
        if (adapterId == kWarpAdapterId) {
            ComPtr<IDXGIFactory4> factory;
            Check(graphics_runtime::CreateFactory2(0, IID_PPV_ARGS(&factory)), "WARP DXGI factory");
            ComPtr<IDXGIAdapter1> adapter;
            Check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "WARP adapter");
            s.Setup(adapter.Get());
            DXGI_ADAPTER_DESC1 description{};
            if (SUCCEEDED(adapter->GetDesc1(&description))) s.adapter = description.Description;
            s.adapterId = kWarpAdapterId;
            return true;
        }
        auto candidates=EnumerateCandidates(adapterId == 0);
        if(candidates.empty()) throw std::runtime_error("No hardware D3D12 adapter");
        bool attempted=false;
        std::string failure;
        for(auto& candidate:candidates) {
            if(adapterId && candidate.id!=adapterId) continue;
            attempted=true;
            if (!adapterId && !Impl::CollectRetired(candidate.id)) {
                failure="Previous skinning submission still pending";
                continue;
            }
            s.Reset();
            try {
                s.Setup(candidate.adapter.Get());
            } catch(const std::exception& e) {
                // Automatic mode falls through to the next adapter; an explicit
                // adapterId has no second entry in this loop.
                failure=e.what();
                continue;
            }
            s.adapter=candidate.name;
            s.adapterId=candidate.id;
            return true;
        }
        s.Reset();
        if(!attempted) throw std::runtime_error("Requested GPU adapter id not found");
        throw std::runtime_error(failure.empty()?std::string("No hardware D3D12 adapter"):failure);
    } catch(const std::exception& e) {
        s.Reset();
        s.error=e.what();
        return false;
    }
}
bool Skinning::Submit(const std::vector<Vertex>& vertices,const std::vector<Bone>& bones,
                     const std::vector<Material>& materials,Parameters p,Ticket& ticket,
                     ID3D12QueryHeap* timestamps, unsigned firstTimestamp,
                     const std::vector<std::uint64_t>* blockRevisions, unsigned dispatchTimestamp) {
    auto& s=*impl; ticket={};
    try {
        RequireInput(s.pipeline.Get(),vertices,bones,materials);
        auto& f=s.frames[s.nextSlot];
        s.Wait(f.waitFence);
        const auto count=s.RecordCompute(f,vertices,bones,materials,p,timestamps,firstTimestamp,blockRevisions,dispatchTimestamp);
        auto b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        f.commands->ResourceBarrier(1,&b);
        if (timestamps) f.commands->EndQuery(timestamps, D3D12_QUERY_TYPE_TIMESTAMP, firstTimestamp + 1);
        ticket=s.SubmitFrame(f,count,timestamps);
        return true;
    } catch(const std::exception& e) {s.error=e.what();return false;}
}
bool Skinning::ReleaseWorkingBuffers() {
    auto& s=*impl;
    try {
        for(auto& f:s.frames) s.Wait(f.waitFence);
        for(auto& f:s.frames) {
            f.seedSource.Reset();
            f.storage={}; f.input=nullptr; f.vertexUpload.Reset(); f.bones.Reset();
            f.materials.Reset(); f.output.Reset(); f.readback.Reset(); f.packed.Reset(); f.packedReady=false;
            f.geometryRevision=0; f.uploadedVertices=0;
            f.waitFence=0; f.generation=0; f.finalInputFence=0; f.vertexCount=0; f.outputReady=false;
        }
        s.nextSlot=0;
        return true;
    } catch(const std::exception& e) {s.error=e.what();return false;}
}
bool Skinning::SubmitAndReadback(const std::vector<Vertex>& vertices,const std::vector<Bone>& bones,
                                 const std::vector<Material>& materials,Parameters p,
                                 std::vector<Output>& output,Ticket* ticket) {
    auto& s=*impl;
    try {
        if(ticket) *ticket={};
        RequireInput(s.pipeline.Get(),vertices,bones,materials);
        auto& f=s.frames[s.nextSlot];
        s.Wait(f.waitFence);
        const auto bytes=vertices.size()*sizeof(Output);
        s.Buffer(f.readback,bytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        const auto count=s.RecordCompute(f,vertices,bones,materials,p);
        // One command list carries the dispatch, the output copy and the state
        // restoration, so only this submission's fence is waited on below.
        auto b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
        f.commands->ResourceBarrier(1,&b);
        f.commands->CopyBufferRegion(f.readback.Get(),0,f.output.Get(),0,bytes);
        b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        f.commands->ResourceBarrier(1,&b);
        const auto submitted=s.SubmitFrame(f,count);
        s.Wait(submitted.fence);
        output.resize(count);
        void* mapped=nullptr; D3D12_RANGE range{0,bytes};
        Check(f.readback->Map(0,&range,&mapped),"Map readback");
        std::memcpy(output.data(),mapped,bytes);
        D3D12_RANGE noWrite{0,0}; f.readback->Unmap(0,&noWrite);
        if(ticket) *ticket=submitted;
        return true;
    } catch(const std::exception& e) {s.error=e.what();return false;}
}
bool Skinning::SubmitAndReadbackCompact(const std::vector<Vertex>& vertices,const std::vector<Bone>& bones,
                                        const std::vector<Material>& materials,Parameters p,
                                        unsigned additionalUvCount,std::vector<unsigned char>& output) {
    auto& s=*impl;
    try {
        if(additionalUvCount>4) throw std::runtime_error("Invalid compact UV count");
        RequireInput(s.pipeline.Get(),vertices,bones,materials);
        s.PreparePackPipeline();
        auto& f=s.frames[s.nextSlot];
        s.Wait(f.waitFence);
        const auto bodyBytes=32u+16u*additionalUvCount;
        const auto bytes=vertices.size()*(bodyBytes+16u);
        if(s.Buffer(f.packed,bytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) f.packedReady=false;
        s.Buffer(f.readback,bytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        const auto count=s.RecordCompute(f,vertices,bones,materials,p);
        auto b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        f.commands->ResourceBarrier(1,&b);
        if(f.packedReady) {
            b=Transition(f.packed.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            f.commands->ResourceBarrier(1,&b);
        }
        f.commands->SetPipelineState(s.packPipeline.Get());
        f.commands->SetComputeRootShaderResourceView(0,f.output->GetGPUVirtualAddress());
        f.commands->SetComputeRootUnorderedAccessView(3,f.packed->GetGPUVirtualAddress());
        const UINT constants[]={count,bodyBytes};
        f.commands->SetComputeRoot32BitConstants(4,2,constants,0);
        f.commands->Dispatch(GroupCount(count),1,1);
        b=Transition(f.packed.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
        f.commands->ResourceBarrier(1,&b);
        f.commands->CopyBufferRegion(f.readback.Get(),0,f.packed.Get(),0,bytes);
        const auto submitted=s.SubmitFrame(f,count,nullptr,true);
        s.Wait(submitted.fence);output.resize(bytes);
        void* mapped=nullptr;D3D12_RANGE range{0,bytes};
        Check(f.readback->Map(0,&range,&mapped),"Map compact readback");
        std::memcpy(output.data(),mapped,bytes);
        D3D12_RANGE noWrite{0,0};f.readback->Unmap(0,&noWrite);
        return true;
    } catch(const std::exception& e) {s.error=e.what();return false;}
}
ID3D12Resource* Skinning::OutputResource(Ticket t) const {
    if(t.slot>=impl->frames.size() || !t.fence) return nullptr;
    const auto& frame=impl->frames[t.slot];
    return frame.generation==t.fence && frame.vertexCount==t.count ? frame.output.Get() : nullptr;
}
std::uint64_t Skinning::OutputAllocation(Ticket t) const {
    return OutputResource(t) ? impl->frames[t.slot].outputAllocation : 0;
}
ID3D12Resource* Skinning::InputResource(Ticket t) const {
    if (!OutputResource(t)) return nullptr;
    const auto& frame=impl->frames[t.slot];
    return !frame.finalInputFence && frame.input ? frame.input->vertices.Get() : nullptr;
}
ID3D12Resource* Skinning::BoneResource(Ticket t) const {
    return OutputResource(t) ? impl->frames[t.slot].bones.Get() : nullptr;
}
bool Skinning::RecordViewEdges(Ticket t, ID3D12GraphicsCommandList* commands, ID3D12Resource* viewMaterials,
                               std::uint32_t materialCount, std::uint32_t modelVertexCount, ID3D12Resource* output) {
    auto& s=*impl;
    try {
        auto* vertices=InputResource(t);
        auto* deformed=OutputResource(t);
        if (!vertices || !deformed || !t.count || t.count>65535u*kThreadsPerGroup ||
            modelVertexCount>t.count || !materialCount || materialCount!=s.frames[t.slot].materialCount)
            throw std::runtime_error("Invalid view edge ticket or range");
        const auto local=[&](ID3D12DeviceChild* child) {
            ComPtr<ID3D12Device> device;
            return child && SUCCEEDED(child->GetDevice(IID_PPV_ARGS(&device))) && device.Get()==s.device.Get();
        };
        if (!local(commands) || commands->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT ||
            !local(viewMaterials) || !local(output) || viewMaterials==output)
            throw std::runtime_error("Invalid view edge resources or device");
        // A different ticket may still be supplying temporal history.
        for (const auto& frame:s.frames) {
            if (output==frame.output.Get() || output==frame.storage.vertices.Get() ||
                output==frame.packed.Get() || viewMaterials==frame.bones.Get())
                throw std::runtime_error("View edge buffers alias skinning resources");
        }
        D3D12_HEAP_PROPERTIES heap{};
        const auto table=viewMaterials->GetDesc();
        const auto target=output->GetDesc();
        if (table.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || table.Width<UINT64(materialCount)*sizeof(Material) ||
            (table.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
            FAILED(viewMaterials->GetHeapProperties(&heap,nullptr)) || heap.Type!=D3D12_HEAP_TYPE_UPLOAD ||
            target.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || target.Width<UINT64(t.count)*sizeof(Output) ||
            !(target.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
            throw std::runtime_error("Invalid view edge buffer size or usage");
        Check(s.device->GetDeviceRemovedReason(),"view edge device");
        if (!s.viewEdgePipeline) {
            const D3D_SHADER_MACRO defines[]={{"MMS_VIEW_EDGES","1"},{nullptr,nullptr}};
            s.CreateSkinningPipeline(s.viewEdgePipeline,defines);
        }
        commands->SetComputeRootSignature(s.root.Get());
        commands->SetPipelineState(s.viewEdgePipeline.Get());
        commands->SetComputeRootShaderResourceView(0,vertices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(1,deformed->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(2,viewMaterials->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(3,output->GetGPUVirtualAddress());
        const UINT constants[]={t.count,modelVertexCount,materialCount};
        commands->SetComputeRoot32BitConstants(4,3,constants,0);
        commands->Dispatch(GroupCount(t.count),1,1);
        return true;
    } catch(const std::exception& e) {s.error=e.what();return false;}
}
bool Skinning::Wait(Ticket t) {
    try {
        if(!OutputResource(t)) throw std::runtime_error("Expired GPU skinning ticket");
        impl->Wait(t.fence);return true;
    } catch(const std::exception& e) {impl->error=e.what();return false;}
}
bool Skinning::RetainForQueuedGraphics(Ticket t, InputUse use) {
    try {
        if(!OutputResource(t)) throw std::runtime_error("Expired GPU skinning ticket");
        auto& frame=impl->frames[t.slot];
        const auto signal=impl->Track(frame);
        if (use==InputUse::Final && !frame.finalInputFence) frame.finalInputFence=signal;
        return true;
    } catch(const std::exception& e) {impl->error=e.what();return false;}
}
bool Skinning::Readback(Ticket t,std::vector<Output>& output) {
    auto& s=*impl;
    try {
        if(!OutputResource(t)) throw std::runtime_error("Expired GPU skinning ticket");
        auto& f=s.frames[t.slot]; s.Wait(f.waitFence);
        const auto bytes=std::size_t(t.count)*sizeof(Output);
        s.Buffer(f.readback,bytes,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        Check(f.allocator->Reset(),"readback Reset allocator");
        Check(f.commands->Reset(f.allocator.Get(),nullptr),"readback Reset list");
        auto b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);
        f.commands->ResourceBarrier(1,&b);
        f.commands->CopyBufferRegion(f.readback.Get(),0,f.output.Get(),0,bytes);
        b=Transition(f.output.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        f.commands->ResourceBarrier(1,&b);
        s.Execute(f);
        s.Wait(s.Track(f)); output.resize(t.count);
        void* mapped=nullptr; D3D12_RANGE range{0,bytes};
        Check(f.readback->Map(0,&range,&mapped),"Map readback");
        std::memcpy(output.data(),mapped,bytes); D3D12_RANGE noWrite{0,0}; f.readback->Unmap(0,&noWrite);
        return true;
    } catch(const std::exception& e) {s.error=e.what();return false;}
}
}
#else
namespace mikumikustudio::gpu {
struct Skinning::Impl { std::string error = "DX12 support is disabled in this build"; };
Skinning::Skinning():impl(std::make_unique<Impl>()){}
Skinning::~Skinning()=default;
const char* Skinning::Error() const{return impl->error.c_str();}
const wchar_t* Skinning::AdapterName() const{return L"";}
ID3D12Device* Skinning::Device() const{return nullptr;}
ID3D12CommandQueue* Skinning::Queue() const{return nullptr;}
std::vector<Adapter> EnumerateAdapters(){return {};}
bool Skinning::Initialize(bool,std::uint64_t){return false;}
bool Skinning::ReleaseWorkingBuffers(){return true;}
bool Skinning::Submit(const std::vector<Vertex>&,const std::vector<Bone>&,
                      const std::vector<Material>&,Parameters,Ticket&,ID3D12QueryHeap*,unsigned,
                      const std::vector<std::uint64_t>*,unsigned){return false;}
bool Skinning::SubmitAndReadback(const std::vector<Vertex>&,const std::vector<Bone>&,
                                 const std::vector<Material>&,Parameters,
                                 std::vector<Output>&,Ticket*){return false;}
bool Skinning::SubmitAndReadbackCompact(const std::vector<Vertex>&,const std::vector<Bone>&,
                                        const std::vector<Material>&,Parameters,unsigned,
                                        std::vector<unsigned char>&){return false;}
bool Skinning::Readback(Ticket,std::vector<Output>&){return false;}
bool Skinning::Wait(Ticket){return false;}
ID3D12Resource* Skinning::OutputResource(Ticket) const{return nullptr;}
std::uint64_t Skinning::OutputAllocation(Ticket) const{return 0;}
ID3D12Resource* Skinning::InputResource(Ticket) const{return nullptr;}
ID3D12Resource* Skinning::BoneResource(Ticket) const{return nullptr;}
bool Skinning::RecordViewEdges(Ticket,ID3D12GraphicsCommandList*,ID3D12Resource*,std::uint32_t,
                               std::uint32_t,ID3D12Resource*){return false;}
bool Skinning::RetainForQueuedGraphics(Ticket, InputUse){return false;}
}
#endif
