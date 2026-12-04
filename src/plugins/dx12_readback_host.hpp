#pragma once
#include "dx12_readback_protocol.hpp"
#include <Windows.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <stdexcept>

namespace mikumikustudio::plugins {

// Process-owned GPU obligations outlive the Manager and NativeRenderer. Unknown
// healthy-queue work is deliberately quarantined within the same hard quotas.
class Dx12ReadbackHost {
    template<class T> using Com = Microsoft::WRL::ComPtr<T>;
    struct Submission {
        Com<ID3D12Device> device;
        Com<ID3D12CommandQueue> queue;
        Com<ID3D12Fence> fence, drain;
        uint64_t value=0;
        bool drainAttempted=false;
        HRESULT drainResult=E_PENDING;
        void TryDrain() noexcept {
            if (drainAttempted) return;
            drainAttempted=true;
            drainResult=device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&drain));
            if (SUCCEEDED(drainResult)) drainResult=queue->Signal(drain.Get(),1);
        }
    };
    struct Job {
        uint64_t owner=0, transaction=0, generation=0, serial=0, offset=0, bytes=0;
        uint64_t gpuCharge=0, cpuCharge=0;
        bool published=false;
        Dx12ReadbackProtocol protocol;
        Com<ID3D12Resource> source, readback;
        Com<ID3D12Heap> heap;
        Com<ID3D12GraphicsCommandList> commands;
        Com<ID3D12CommandAllocator> allocator;
        std::shared_ptr<Submission> submission;
        std::unique_ptr<unsigned char[]> cpu;
    };
public:
    struct Client { DWORD thread=0; uint64_t owner=0; bool retired=true; };
    class Callback;
    class Frame {
        friend class Dx12ReadbackHost;
        struct List { ID3D12GraphicsCommandList* commands=nullptr; ID3D12CommandAllocator* allocator=nullptr; };
        Dx12ReadbackHost& host_;
        ID3D12Device* device_;
        ID3D12CommandQueue* queue_;
        uint64_t generation_, serial_, transaction_;
        std::array<List,512> lists_{};
        size_t listCount_=0;
        std::shared_ptr<Submission> submission_;
        bool executed_=false, signaled_=false;
        const List* Find(ID3D12GraphicsCommandList* list) const noexcept {
            for (size_t i=0;i<listCount_;++i) if (lists_[i].commands==list) return &lists_[i];
            return nullptr;
        }
    public:
        Frame(ID3D12Device* device, ID3D12CommandQueue* queue, uint64_t generation, uint64_t serial,
              ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator)
            :host_(Get()),device_(device),queue_(queue),generation_(generation),serial_(serial),transaction_(host_.Next()) {
            if (host_.frame_ || !device || !queue || !generation || !serial || !transaction_)
                throw std::runtime_error("invalid readback recording transaction");
            host_.Poll(); host_.frame_=this; Register(list,allocator);
        }
        Frame(const Frame&)=delete;
        ~Frame() noexcept {
            for (auto& entry:host_.jobs_) {
                auto& job=entry.second;
                if (job.transaction!=transaction_) continue;
                if (!job.protocol.NotSubmitted() && executed_ && !signaled_ && job.protocol.SignalFailed(E_FAIL))
                    job.submission->TryDrain();
            }
            host_.frame_=nullptr; host_.Poll();
        }
        void Register(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator) noexcept {
            if (!list || !allocator || Find(list) || listCount_==lists_.size()) return;
            lists_[listCount_++]={list,allocator};
        }
        // Called immediately AFTER the actual ExecuteCommandLists invocation.
        void Executed(ID3D12CommandList* const* adopted, size_t count) noexcept {
            executed_=true;
            for (auto& entry:host_.jobs_) {
                auto& job=entry.second;
                if (job.transaction!=transaction_) continue;
                bool used=false;
                for (size_t i=0;i<count;++i) if (adopted[i]==static_cast<ID3D12CommandList*>(job.commands.Get())) { used=true; break; }
                if (used) job.protocol.Executed(); else job.protocol.NotSubmitted();
            }
        }
        void Signaled(ID3D12Fence* fence, uint64_t value, HRESULT result) noexcept {
            signaled_=true;
            if (submission_ && SUCCEEDED(result)) { submission_->fence=fence; submission_->value=value; }
            for (auto& entry:host_.jobs_) {
                auto& job=entry.second;
                if (job.transaction!=transaction_) continue;
                if (SUCCEEDED(result)) job.protocol.Signaled(value);
                else if (job.protocol.SignalFailed(result)) job.submission->TryDrain();
            }
        }
    };
    class Callback {
        friend class Dx12ReadbackHost;
        Dx12ReadbackHost& host_;
        Callback* previous_;
        uint64_t owner_;
        std::array<Dx12ReadbackRecordingKey,2> grants_{};
        size_t count_=0;
    public:
        explicit Callback(const Client& client, ID3D12GraphicsCommandList* list=nullptr)
            :host_(Get()),previous_(host_.callback_),owner_(client.retired?0:client.owner) {
            host_.callback_=this; host_.GrantBorrowed(list);
        }
        Callback(const Callback&)=delete;
        ~Callback() noexcept { host_.callback_=previous_; }
    };
private:
    DWORD thread_=GetCurrentThreadId();
    uint64_t next_=0;
    Frame* frame_=nullptr;
    Callback* callback_=nullptr;
    std::map<uint64_t,Client*> clients_;
    std::map<MmsHandle,Job> jobs_;
    static constexpr uint64_t MiB=1024*1024;
    static constexpr MmsDx12ReadbackCapsV1 caps_={{sizeof(MmsDx12ReadbackCapsV1),1,0},32,256,16*MiB,256*MiB,128*MiB,512*MiB};
    uint64_t Next() noexcept { return next_==UINT64_MAX?0:++next_; }
    static bool Add(uint64_t a,uint64_t b,uint64_t& out) noexcept { if (b>UINT64_MAX-a) return false; out=a+b; return true; }
    static bool SameDevice(ID3D12Device* a,ID3D12Device* b) noexcept {
        if (!a || !b) return false;
        Com<IUnknown> x,y;
        return SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&x))) && SUCCEEDED(b->QueryInterface(IID_PPV_ARGS(&y))) && x.Get()==y.Get();
    }
    template<class T> static MmsResult Header(const T* value) noexcept {
        if (!value || value->h.size!=sizeof(T)) return MMS_E_ARGUMENT;
        return value->h.major==1 && value->h.minor==0?MMS_OK:MMS_E_VERSION;
    }
    static MmsResult Access(void* context,Client*& client) noexcept {
        client=nullptr;
        auto& host=Get();
        if (GetCurrentThreadId()!=host.thread_) return MMS_E_THREAD;
        if (!context) return MMS_E_ARGUMENT;
        const auto owner=static_cast<uint64_t>(reinterpret_cast<uintptr_t>(context));
        const auto found=host.clients_.find(owner);
        if (found==host.clients_.end()) return MMS_E_NOT_READY;
        client=found->second;
        return client->retired || !client->owner?MMS_E_NOT_READY:MMS_OK;
    }
    template<class F> static MmsResult Boundary(F&& run) noexcept {
        try { return run(); } catch (const std::bad_alloc&) { return MMS_E_MEMORY; } catch (...) { return MMS_E_FAILED; }
    }
    Job* Find(uint64_t owner,MmsHandle ticket) noexcept {
        auto found=jobs_.find(ticket);
        return found!=jobs_.end() && found->second.published && found->second.owner==owner && found->second.protocol.Queryable()?&found->second:nullptr;
    }
    void Clean(Job& job) noexcept {
        if (job.protocol.CanDropGpuObjects()) {
            job.source.Reset(); job.heap.Reset(); job.readback.Reset(); job.commands.Reset(); job.allocator.Reset();
            job.submission.reset(); job.gpuCharge=0;
        }
        const auto state=job.protocol.State();
        if (state!=MMS_DX12_READBACK_RECORDED && state!=MMS_DX12_READBACK_SUBMITTED && state!=MMS_DX12_READBACK_READY) {
            job.cpu.reset(); job.cpuCharge=0;
        }
    }
    void Advance(Job& job) noexcept {
        if (!job.published) return;
        if (!job.submission) { Clean(job); return; }
        auto& proof=*job.submission;
        const auto health=proof.device->GetDeviceRemovedReason();
        if (FAILED(health)) { job.protocol.DeviceLost(health); Clean(job); return; }
        if ((job.protocol.Flags()&MMS_DX12_READBACK_QUARANTINED) && proof.drain && SUCCEEDED(proof.drainResult)) {
            const auto complete=proof.drain->GetCompletedValue();
            const bool healthy=SUCCEEDED(proof.device->GetDeviceRemovedReason());
            job.protocol.UnfencedDrainCompleted(complete,1,true,healthy);
        } else if (proof.fence) {
            const auto complete=proof.fence->GetCompletedValue();
            job.protocol.FenceCompleted(complete,SUCCEEDED(proof.device->GetDeviceRemovedReason()));
        }
        if (job.protocol.NeedsCpuCopy()) {
            const auto before=proof.device->GetDeviceRemovedReason();
            if (FAILED(before)) job.protocol.DeviceLost(before);
            else {
                void* mapped=nullptr; const D3D12_RANGE range{0,static_cast<SIZE_T>(job.bytes)};
                const auto result=job.readback->Map(0,&range,&mapped);
                if (FAILED(result) || !mapped) {
                    if (SUCCEEDED(result)) { const D3D12_RANGE written{0,0}; job.readback->Unmap(0,&written); }
                    const auto after=proof.device->GetDeviceRemovedReason();
                    if (FAILED(after)) job.protocol.DeviceLost(after);
                    else job.protocol.CopyFailed(MMS_E_FAILED,FAILED(result)?result:E_POINTER);
                }
                else {
                    std::memcpy(job.cpu.get(),mapped,static_cast<size_t>(job.bytes));
                    const D3D12_RANGE written{0,0}; job.readback->Unmap(0,&written);
                    const auto after=proof.device->GetDeviceRemovedReason();
                    if (FAILED(after)) job.protocol.DeviceLost(after); else job.protocol.Copied(true);
                }
            }
        }
        Clean(job);
    }
    MmsResult Enqueue(Client& client,const MmsDx12ReadbackScopeV1* scope,const MmsDx12BufferReadbackV1* request,MmsHandle* ticket) {
        if (!ticket) return MMS_E_ARGUMENT;
        const auto sh=Header(scope), rh=Header(request);
        if (sh!=MMS_OK) return sh; if (rh!=MMS_OK) return rh;
        if (!frame_ || !callback_ || callback_->owner_!=client.owner) return MMS_E_STALE;
        const Dx12ReadbackRecordingKey* grant=nullptr;
        for (size_t i=0;i<callback_->count_;++i) {
            const auto& key=callback_->grants_[i];
            if (key.Matches(client.owner,true,key.commands,*scope)) { grant=&key; break; }
        }
        if (!grant) return MMS_E_STALE;
        const auto* list=frame_->Find(grant->commands);
        if (!list || !request->source || !request->byteCount || request->reserved ||
            request->sourceState!=D3D12_RESOURCE_STATE_COPY_SOURCE) return MMS_E_ARGUMENT;
        auto* device=frame_->device_;
        const auto queueMask=frame_->queue_->GetDesc().NodeMask;
        const auto heapMask=queueMask?queueMask:1u;
        if (heapMask&(heapMask-1)) return MMS_E_UNSUPPORTED;
        if (FAILED(device->GetDeviceRemovedReason())) return MMS_E_NOT_READY;
        Com<ID3D12Device> sourceDevice;
        if (FAILED(request->source->GetDevice(IID_PPV_ARGS(&sourceDevice))) || !SameDevice(device,sourceDevice.Get())) return MMS_E_ARGUMENT;
        const auto desc=request->source->GetDesc();
        if (desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER || desc.Layout!=D3D12_TEXTURE_LAYOUT_ROW_MAJOR ||
            request->sourceOffset>desc.Width || request->byteCount>desc.Width-request->sourceOffset) return MMS_E_ARGUMENT;
        D3D12_HEAP_PROPERTIES properties{}; D3D12_HEAP_FLAGS flags{};
        if (FAILED(request->source->GetHeapProperties(&properties,&flags)) || properties.Type!=D3D12_HEAP_TYPE_DEFAULT ||
            properties.CreationNodeMask!=heapMask || properties.VisibleNodeMask!=heapMask)
            return MMS_E_UNSUPPORTED;
        uint64_t sourceBytes=device->GetResourceAllocationInfo(queueMask,1,&desc).SizeInBytes;
        if (!sourceBytes || sourceBytes==UINT64_MAX) return MMS_E_ARGUMENT;
        if (request->backingHeap) {
            Com<ID3D12Device> heapDevice;
            const auto heap=request->backingHeap->GetDesc();
            if (FAILED(request->backingHeap->GetDevice(IID_PPV_ARGS(&heapDevice))) || !SameDevice(device,heapDevice.Get()) ||
                heap.Properties.Type!=D3D12_HEAP_TYPE_DEFAULT || heap.Properties.CreationNodeMask!=heapMask ||
                heap.Properties.VisibleNodeMask!=heapMask || !Add(sourceBytes,heap.SizeInBytes,sourceBytes)) return MMS_E_ARGUMENT;
        }
        D3D12_RESOURCE_DESC staging{}; staging.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; staging.Width=request->byteCount;
        staging.Height=1; staging.DepthOrArraySize=1; staging.MipLevels=1; staging.SampleDesc.Count=1;
        staging.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const auto allocation=device->GetResourceAllocationInfo(queueMask,1,&staging).SizeInBytes;
        uint64_t gpuBytes=0,charge=0;
        if (!allocation || allocation==UINT64_MAX || !Add(sourceBytes,allocation,gpuBytes) || !Add(gpuBytes,request->byteCount,charge))
            return MMS_E_ARGUMENT;
        Poll();
        uint64_t clientBytes=0,totalBytes=0; uint32_t clientTickets=0;
        for (const auto& entry:jobs_) {
            const auto& job=entry.second; const auto bytes=job.gpuCharge+job.cpuCharge; totalBytes+=bytes;
            if (job.owner==client.owner) { ++clientTickets; clientBytes+=bytes; }
        }
        if (request->byteCount>caps_.maxCopyBytes || sourceBytes>caps_.maxSourceBytes || clientTickets>=caps_.maxClientTickets ||
            jobs_.size()>=caps_.maxTotalTickets || charge>caps_.maxClientBytes-clientBytes || charge>caps_.maxTotalBytes-totalBytes)
            return MMS_E_BUSY;
        Job job; job.owner=client.owner; job.transaction=frame_->transaction_; job.generation=scope->deviceGeneration;
        job.serial=scope->frameSerial; job.offset=request->sourceOffset; job.bytes=request->byteCount;
        job.gpuCharge=gpuBytes; job.cpuCharge=request->byteCount;
        const auto handle=Next(); if (!handle) return MMS_E_FAILED;
        auto inserted=jobs_.emplace(handle,std::move(job)); auto& stored=inserted.first->second;
        struct Reservation {
            Dx12ReadbackHost& host; MmsHandle handle; bool recorded=false;
            ~Reservation() { if (!recorded) host.jobs_.erase(handle); }
        } reservation{*this,handle};
        // Reserve BOTH ticket count and peak bytes before CPU/GPU allocation.
        // A reentrant API call sees the reservation but cannot access its handle.
        stored.cpu=std::make_unique<unsigned char[]>(static_cast<size_t>(stored.bytes));
        properties={}; properties.Type=D3D12_HEAP_TYPE_READBACK;
        properties.CreationNodeMask=properties.VisibleNodeMask=heapMask;
        const auto created=device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&staging,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&stored.readback));
        if (FAILED(created)) return created==E_OUTOFMEMORY?MMS_E_MEMORY:MMS_E_FAILED;
        stored.source=request->source; stored.heap=request->backingHeap; stored.commands=list->commands; stored.allocator=list->allocator;
        if (!frame_->submission_) {
            auto proof=std::make_shared<Submission>(); proof->device=device; proof->queue=frame_->queue_; frame_->submission_=std::move(proof);
        }
        stored.submission=frame_->submission_;
        if (client.retired || !stored.protocol.Queryable() || frame_->transaction_!=stored.transaction)
            return MMS_E_NOT_READY;
        // All potentially allocating work and both quotas precede this point.
        reservation.recorded=true; stored.published=true;
        stored.commands->CopyBufferRegion(stored.readback.Get(),0,stored.source.Get(),stored.offset,stored.bytes);
        if (client.retired) return MMS_E_NOT_READY;
        *ticket=handle; return MMS_OK;
    }
public:
    static Dx12ReadbackHost& Get() {
        // Intentional process lifetime: a healthy queue with unknown completion
        // cannot be made safe by a C++ destructor. The retained work is bounded.
        static auto* host=new Dx12ReadbackHost;
        return *host;
    }
    MmsResult Open(Client& client) noexcept {
        return Boundary([&] {
            if (GetCurrentThreadId()!=thread_) return MMS_E_THREAD;
            if (client.owner || client.thread) return MMS_E_CONFLICT;
            const auto owner=Next(); if (!owner) return MMS_E_FAILED;
            if (!clients_.emplace(owner,&client).second) return MMS_E_FAILED;
            // Publish only after the registry allocation has succeeded.
            client.thread=thread_; client.owner=owner; client.retired=false;
            return MMS_OK;
        });
    }
    void Retire(Client& client) noexcept {
        clients_.erase(client.owner);
        client.retired=true;
        for (auto& entry:jobs_) if (entry.second.owner==client.owner) entry.second.protocol.RetireOwner();
        Poll();
    }
    void Poll() noexcept {
        for (auto it=jobs_.begin();it!=jobs_.end();) {
            Advance(it->second);
            if (!it->second.protocol.KeepsTicketCharge()) it=jobs_.erase(it); else ++it;
        }
    }
    void RegisterList(ID3D12Device* device,uint64_t generation,uint64_t serial,
                      ID3D12GraphicsCommandList* list,ID3D12CommandAllocator* allocator) noexcept {
        if (frame_ && frame_->device_==device && frame_->generation_==generation && frame_->serial_==serial)
            frame_->Register(list,allocator);
    }
    void GrantBorrowed(ID3D12GraphicsCommandList* list) noexcept {
        if (!frame_ || !callback_ || !callback_->owner_ || !frame_->Find(list)) return;
        for (size_t i=0;i<callback_->count_;++i) if (callback_->grants_[i].commands==list) return;
        if (callback_->count_==callback_->grants_.size()) return;
        const auto nonce=Next(); if (!nonce) return;
        callback_->grants_[callback_->count_++]={callback_->owner_,nonce,frame_->generation_,frame_->serial_,list};
    }
    MmsDx12ReadbackApiV1 Api(Client& client) noexcept {
        return {{sizeof(MmsDx12ReadbackApiV1),1,0},reinterpret_cast<void*>(static_cast<uintptr_t>(client.owner)),
            [](void* p,MmsDx12ReadbackCapsV1* out) -> MmsResult { return Boundary([&] {
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                if (const auto r=Header(out); r!=MMS_OK) return r;
                Get().Poll(); *out=caps_; return MMS_OK;
            }); },
            [](void* p,ID3D12GraphicsCommandList* commands,MmsDx12ReadbackScopeV1* out) -> MmsResult { return Boundary([&] {
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                if (const auto r=Header(out); r!=MMS_OK) return r;
                auto& host=Get(); auto* callback=host.callback_;
                if (!commands || !callback || callback->owner_!=client->owner) return MMS_E_NOT_READY;
                for (size_t i=0;i<callback->count_;++i) if (callback->grants_[i].commands==commands) {
                    const auto& key=callback->grants_[i]; *out={{sizeof(*out),1,0},key.recording,key.generation,key.serial}; return MMS_OK;
                }
                return MMS_E_NOT_READY;
            }); },
            [](void* p,const MmsDx12ReadbackScopeV1* scope,const MmsDx12BufferReadbackV1* request,MmsHandle* ticket) -> MmsResult { return Boundary([&] {
                if (ticket) *ticket=0;
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                return Get().Enqueue(*client,scope,request,ticket);
            }); },
            [](void* p,MmsHandle ticket,MmsDx12ReadbackInfoV1* out) -> MmsResult { return Boundary([&] {
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                if (const auto r=Header(out); r!=MMS_OK) return r;
                auto& host=Get(); host.Poll(); auto* job=host.Find(client->owner,ticket); if (!job) return MMS_E_NOT_FOUND;
                *out={{sizeof(*out),1,0},job->generation,job->serial,job->offset,job->bytes,job->protocol.State(),job->protocol.Flags(),
                    job->protocol.Result(),job->protocol.GpuResult(),job->gpuCharge+job->cpuCharge}; return MMS_OK;
            }); },
            [](void* p,MmsHandle ticket,void* destination,uint64_t capacity,uint64_t* written) -> MmsResult { return Boundary([&] {
                if (!written) return MMS_E_ARGUMENT; *written=0;
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                auto& host=Get(); host.Poll(); auto* job=host.Find(client->owner,ticket); if (!job) return MMS_E_NOT_FOUND;
                if (job->protocol.State()!=MMS_DX12_READBACK_READY) return MMS_E_NOT_READY;
                if (!destination || capacity<job->bytes) return MMS_E_ARGUMENT;
                std::memcpy(destination,job->cpu.get(),static_cast<size_t>(job->bytes)); *written=job->bytes; return MMS_OK;
            }); },
            [](void* p,MmsHandle ticket) -> MmsResult { return Boundary([&] {
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                auto& host=Get(); auto* job=host.Find(client->owner,ticket); if (!job) return MMS_E_NOT_FOUND;
                job->protocol.Cancel(); host.Poll(); return MMS_OK;
            }); },
            [](void* p,MmsHandle ticket) -> MmsResult { return Boundary([&] {
                Client* client=nullptr; if (const auto r=Access(p,client); r!=MMS_OK) return r;
                auto& host=Get(); auto* job=host.Find(client->owner,ticket); if (!job) return MMS_E_NOT_FOUND;
                job->protocol.Release(); host.Poll(); return MMS_OK;
            }); }};
    }
};
} // namespace mikumikustudio::plugins
