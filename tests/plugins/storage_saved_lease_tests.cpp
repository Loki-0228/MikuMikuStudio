#include "../../src/plugins/storage_store.hpp"
#include <cstdint>
#include <cstdio>
#include <limits>
#include <thread>

namespace mikumikustudio::plugins {
struct StorageStoreTestAccess {
    static void Next(StorageStore& s,MmsHandle h) { s.next_=h; }
    static void Total(StorageStore& s,uint64_t bytes) { s.savedLeaseBytes_=bytes; }
    static uint64_t Total(const StorageStore& s) { return s.savedLeaseBytes_; }
};
}
using namespace mikumikustudio::plugins;
namespace {
unsigned checks=0,failures=0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); } } while (false)
constexpr uint64_t MiB=1024ull*1024;
StoredRecords Records(unsigned char a,unsigned char b) {
    StoredRecords records;
    records["a"]={1,std::vector<unsigned char>(1024,a)};
    records["b"]={2,std::vector<unsigned char>(1024,b)};
    return records;
}
struct Result { MmsBytes bytes{}; uint32_t schema=0; MmsHandle lease=0; };
MmsResult Read(const MmsStorageApiV1& api,Result& r) {return api.readSaved(api.context,&r.bytes,&r.schema,&r.lease);}
void Run() {
    StorageStore store;StorageClient a,b;a.id="a";b.id="b";
    const auto api=store.Api(a),other=store.Api(b);
    auto first=Records(0x31,0x32); store.Saved(first);
    Result x,y,z;
    CHECK(Read(api,x)==MMS_OK && x.lease && x.schema==1 && x.bytes.bytes==1024);
    CHECK(Read(api,y)==MMS_OK && y.lease!=x.lease && y.bytes.data==x.bytes.data);
    CHECK(a.savedLeaseBytes==1024 && StorageStoreTestAccess::Total(store)==1024);
    CHECK(Read(other,z)==MMS_OK && z.bytes.data!=x.bytes.data && b.savedLeaseBytes==1024);
    other.releaseSaved(other.context,x.lease);
    CHECK(store.HasLeases(a) && a.savedLeaseBytes==1024);
    api.releaseSaved(api.context,x.lease);
    CHECK(a.savedLeaseBytes==1024 && static_cast<const unsigned char*>(y.bytes.data)[0]==0x31);
    auto second=Records(0x41,0x42);store.Saved(second);
    Result newer;CHECK(Read(api,newer)==MMS_OK && newer.bytes.data!=y.bytes.data &&
        static_cast<const unsigned char*>(newer.bytes.data)[0]==0x41 && static_cast<const unsigned char*>(y.bytes.data)[0]==0x31);
    CHECK(a.savedLeaseBytes==2048 && StorageStoreTestAccess::Total(store)==3072);
    api.releaseSaved(api.context,y.lease);CHECK(a.savedLeaseBytes==1024);
    // Restore-only preparation/commit must not change published saved data or
    // invalidate the current snapshot, including when there are no providers.
    CHECK(store.PrepareRestore({})==MMS_OK);
    Result whilePrepared;CHECK(Read(api,whilePrepared)==MMS_OK && whilePrepared.bytes.data==newer.bytes.data);
    CHECK(store.Commit());Result after;CHECK(Read(api,after)==MMS_OK && after.bytes.data==newer.bytes.data);
    api.releaseSaved(api.context,whilePrepared.lease);api.releaseSaved(api.context,after.lease);
    auto replacement=Records(0x61,0x62);
    CHECK(store.Prepare(std::move(replacement))==MMS_OK && store.Commit());
    Result reloaded;CHECK(Read(api,reloaded)==MMS_OK && reloaded.bytes.data!=newer.bytes.data &&
        static_cast<const unsigned char*>(reloaded.bytes.data)[0]==0x61 && static_cast<const unsigned char*>(newer.bytes.data)[0]==0x41);
    api.releaseSaved(api.context,reloaded.lease);
    api.releaseSaved(api.context,newer.lease);other.releaseSaved(other.context,z.lease);
    CHECK(a.savedLeaseBytes==0 && b.savedLeaseBytes==0 && StorageStoreTestAccess::Total(store)==0);
    CHECK(store.Retire(a) && store.Retire(b));

    // Exercise byte-limit arithmetic without allocating hundreds of MiB.
    auto third=Records(0x51,0x52);store.Saved(third);
    a.savedLeaseBytes=128*MiB-1023;
    Result unchanged{{reinterpret_cast<const void*>(static_cast<uintptr_t>(7)),9},11,13};
    CHECK(Read(api,unchanged)==MMS_E_MEMORY && unchanged.bytes.data==reinterpret_cast<const void*>(static_cast<uintptr_t>(7)) &&
        unchanged.bytes.bytes==9 && unchanged.schema==11 && unchanged.lease==13);
    a.savedLeaseBytes=0;StorageStoreTestAccess::Total(store,256*MiB-1023);
    CHECK(Read(api,unchanged)==MMS_E_MEMORY && unchanged.lease==13);
    StorageStoreTestAccess::Total(store,0);
    CHECK(Read(api,unchanged)==MMS_OK);
    api.releaseSaved(api.context,unchanged.lease);
    CHECK(StorageStoreTestAccess::Total(store)==0);
    StorageStoreTestAccess::Next(store,(std::numeric_limits<MmsHandle>::max)()-1);
    Result last;CHECK(Read(api,last)==MMS_OK && last.lease==(std::numeric_limits<MmsHandle>::max)()-1);
    Result exhausted{{reinterpret_cast<const void*>(static_cast<uintptr_t>(7)),9},11,13};
    CHECK(Read(api,exhausted)==MMS_E_BUSY && exhausted.lease==13 && exhausted.schema==11 && exhausted.bytes.bytes==9);
    CHECK(Read(api,exhausted)==MMS_E_BUSY && exhausted.lease==13);
    api.releaseSaved(api.context,last.lease);
}

void LifecycleAndThread() {
    StorageStore store;StorageClient client;client.id="a";const auto api=store.Api(client);
    Result missing{{reinterpret_cast<const void*>(static_cast<uintptr_t>(7)),9},11,13};
    CHECK(Read(api,missing)==MMS_E_NOT_FOUND && missing.bytes.data==reinterpret_cast<const void*>(static_cast<uintptr_t>(7)) &&
          missing.bytes.bytes==9 && missing.schema==11 && missing.lease==13);
    auto records=Records(0x31,0x32);store.Saved(records);
    Result held;CHECK(Read(api,held)==MMS_OK);
    MmsResult wrongThread=MMS_OK;Result wrong{{reinterpret_cast<const void*>(static_cast<uintptr_t>(7)),9},11,13};
    std::thread worker([&] { wrongThread=Read(api,wrong);api.releaseSaved(api.context,held.lease); });worker.join();
    CHECK(wrongThread==MMS_E_THREAD && wrong.bytes.data==reinterpret_cast<const void*>(static_cast<uintptr_t>(7)) &&
          wrong.bytes.bytes==9 && wrong.schema==11 && wrong.lease==13);
    CHECK(store.HasLeases(client) && client.savedLeaseBytes==1024 && !store.Retire(client));
    client.stopping=true;
    Result stopped{{reinterpret_cast<const void*>(static_cast<uintptr_t>(7)),9},11,13};
    CHECK(Read(api,stopped)==MMS_E_NOT_READY && stopped.lease==13 && stopped.schema==11 && stopped.bytes.bytes==9);
    CHECK(!store.Retire(client) && static_cast<const unsigned char*>(held.bytes.data)[0]==0x31);
    api.releaseSaved(api.context,held.lease);
    CHECK(client.savedLeaseBytes==0 && !store.HasLeases(client) && store.Retire(client));
}

void ProjectSaveCallbacks() {
    struct State { int captured = 0, released = 0, history = 0, finished = 0; MmsResult result = MMS_OK; const MmsStorageApiV1* reader = nullptr; Result receipt; };
    State state;
    StorageStore store;
    StorageClient client;
    client.id = "fixture";
    MmsSerializerV1_1 table{};
    auto& base = table.base;
    base.h = {sizeof(table), 1, 1};
    base.context = &state;
    base.prepareLoad = [](void*, MmsBytes, uint32_t, MmsHandle* h) { *h = 1; return MMS_OK; };
    base.commitLoad = base.cancelLoad = [](void*, MmsHandle) {};
    base.save = [](void* ctx, MmsBytes* data, uint32_t* schema, MmsHandle* h) {
        ++static_cast<State*>(ctx)->history;
        *data = {}; *schema = 1; *h = 2; return MMS_OK;
    };
    base.releaseBytes = [](void* ctx, MmsHandle h) { CHECK(h == 2); ++static_cast<State*>(ctx)->released; };
    table.captureProject = [](void* ctx, const MmsProjectSaveRequestV1* request, MmsBytes* bytes, uint32_t* schema, MmsHandle* h) {
        CHECK(request->requestId && request->kind == MMS_PROJECT_SAVE_COPY && request->sceneGeneration == 17);
        CHECK(std::wstring(request->projectPath) == L"X:\\copy.pmm");
        ++static_cast<State*>(ctx)->captured;
        *schema = 4; *bytes = {}; *h = 2; return MMS_OK;
    };
    table.finished = [](void* ctx, const MmsProjectSaveRequestV1*, MmsResult result) {
        auto& state = *static_cast<State*>(ctx); ++state.finished; state.result = result;
        if (state.reader) CHECK(Read(*state.reader, state.receipt) == MMS_OK);
    };
    // A larger allocation does not opt a V1.0 serializer into V1.1 callbacks.
    auto padded = table;
    padded.base.h.minor = 0;
    StorageClient legacyClient;
    legacyClient.id = "padded-legacy";
    State legacyState;
    padded.base.context = &legacyState;
    MmsHandle legacyHandle = 0;
    CHECK(store.Register(legacyClient, Text(legacyClient.id), &padded, sizeof(padded), &legacyHandle) == MMS_OK);
    StorageSaveBatch legacyBatch;
    StoredRecords legacyRecords;
    CHECK(store.Capture(legacyRecords, &legacyBatch) == MMS_OK && legacyState.history == 1 &&
          legacyState.captured == 0 && legacyState.released == 1 && legacyBatch.participants.empty());
    store.FinishSave(legacyBatch, MMS_OK);
    CHECK(legacyState.finished == 0 && store.Unregister(legacyClient, legacyHandle) == MMS_OK);

    auto unsupported = table;
    MmsHandle untouchedHandle = 91;
    unsupported.base.h.minor = 2;
    CHECK(store.Register(client, Text(client.id), &unsupported, sizeof(unsupported), &untouchedHandle) ==
          MMS_E_ARGUMENT && untouchedHandle == 91);
    unsupported.base.h.minor = 1;
    unsupported.base.h.size = sizeof(MmsSerializerV1);
    CHECK(store.Register(client, Text(client.id), &unsupported, sizeof(unsupported), &untouchedHandle) ==
          MMS_E_ARGUMENT && untouchedHandle == 91);
    MmsHandle old = 0, replacement = 0;
    CHECK(store.Register(client, Text(client.id), &table, sizeof(base), &old) == MMS_E_ARGUMENT && !old);
    CHECK(store.Register(client, Text(client.id), &table, sizeof(table), &old) == MMS_OK);
    StoredRecords records;
    CHECK(store.Capture(records) == MMS_OK && state.history == 1 && !state.captured && records.at(client.id).schema == 1);
    StorageSaveBatch pending;
    pending.destination = L"X:\\copy.pmm"; pending.generation = 17; pending.kind = MMS_PROJECT_SAVE_COPY;
    CHECK(store.Capture(records, &pending) == MMS_OK && state.captured == 1 && records.at(client.id).schema == 4);
    CHECK(store.Unregister(client, old) == MMS_OK);
    CHECK(store.Register(client, Text(client.id), &table, sizeof(table), &replacement) == MMS_OK && old != replacement);
    store.FinishSave(pending, MMS_OK);
    CHECK(!state.finished);
    CHECK(store.Capture(records, &pending) == MMS_OK);
    store.FinishSave(pending, MMS_E_FAILED);
    store.FinishSave(pending, MMS_OK);
    CHECK(state.finished == 1 && state.result == MMS_E_FAILED && state.released == 3);
    StorageClient other;
    other.id = "second";
    table.captureProject = [](void*, const MmsProjectSaveRequestV1*, MmsBytes*, uint32_t*, MmsHandle*) {
        return MMS_E_FAILED;
    };
    MmsHandle rejecting = 0;
    CHECK(store.Register(other, Text(other.id), &table, sizeof(table), &rejecting) == MMS_OK);
    StoredRecords untouched;
    CHECK(store.Capture(untouched, &pending) == MMS_E_FAILED && untouched.empty());
    CHECK(pending.participants.size() == 1 && pending.participants.front() == replacement);
    store.FinishSave(pending, MMS_E_FAILED);
    CHECK(state.finished == 2 && state.result == MMS_E_FAILED && state.released == 4);
    CHECK(store.Unregister(other, rejecting) == MMS_OK);
    CHECK(store.Capture(records, &pending) == MMS_OK);
    StoredRecords baseline{{client.id, {7, {0x31}}}};
    store.Saved(baseline);
    const auto api = store.Api(client);
    state.reader = &api;
    CHECK(store.Prepare({{client.id, {8, {0x42}}}}) == MMS_OK);
    store.FinishSave(pending, MMS_OK);
    CHECK(state.finished == 3 && state.result == MMS_OK && pending.participants.empty());
    CHECK(state.receipt.schema == 7 && state.receipt.bytes.bytes == 1 &&
          static_cast<const unsigned char*>(state.receipt.bytes.data)[0] == 0x31);
    CHECK(store.Commit());
    Result adopted;
    CHECK(Read(api, adopted) == MMS_OK && adopted.schema == 8 && adopted.bytes.bytes == 1 &&
          static_cast<const unsigned char*>(adopted.bytes.data)[0] == 0x42);
    CHECK(state.receipt.bytes.bytes == 1 && static_cast<const unsigned char*>(state.receipt.bytes.data)[0] == 0x31);
    api.releaseSaved(api.context, adopted.lease);
    api.releaseSaved(api.context, state.receipt.lease);
    CHECK(!store.HasLeases(client));
    store.FinishSave(pending, MMS_E_FAILED);
    CHECK(state.finished == 3);
    state.reader = nullptr;
    CHECK(store.Capture(records, &pending) == MMS_OK && store.PrepareRestore({}) == MMS_OK);
    store.FinishSave(pending, MMS_OK);
    CHECK(state.finished == 4 && state.result == MMS_OK && store.Commit());
}

void RealByteQuota() {
    StorageStore store;StorageClient client;client.id="a";const auto api=store.Api(client);
    auto publish=[&](std::size_t size,unsigned char value) {
        StoredRecords next;next["a"]={1,std::vector<unsigned char>(size,value)};
        store.Saved(next);
    };
    publish(64*MiB,0x11);
    Result first,alias;CHECK(Read(api,first)==MMS_OK && first.bytes.bytes==64*MiB);
    CHECK(Read(api,alias)==MMS_OK && alias.bytes.data==first.bytes.data && client.savedLeaseBytes==64*MiB);
    publish(64*MiB,0x22);
    Result second;CHECK(Read(api,second)==MMS_OK && second.bytes.bytes==64*MiB && client.savedLeaseBytes==128*MiB);
    CHECK(static_cast<const unsigned char*>(first.bytes.data)[0]==0x11 &&
          static_cast<const unsigned char*>(second.bytes.data)[0]==0x22);
    publish(1,0x33);
    Result blocked{{reinterpret_cast<const void*>(static_cast<uintptr_t>(7)),9},11,13};
    CHECK(Read(api,blocked)==MMS_E_MEMORY && blocked.bytes.data==reinterpret_cast<const void*>(static_cast<uintptr_t>(7)) &&
          blocked.bytes.bytes==9 && blocked.schema==11 && blocked.lease==13);
    api.releaseSaved(api.context,first.lease);
    CHECK(client.savedLeaseBytes==128*MiB && Read(api,blocked)==MMS_E_MEMORY);
    api.releaseSaved(api.context,alias.lease);
    CHECK(client.savedLeaseBytes==64*MiB && Read(api,blocked)==MMS_OK &&
          blocked.bytes.bytes==1 && static_cast<const unsigned char*>(blocked.bytes.data)[0]==0x33);
    api.releaseSaved(api.context,blocked.lease);api.releaseSaved(api.context,second.lease);
    CHECK(client.savedLeaseBytes==0 && StorageStoreTestAccess::Total(store)==0);
}
}
int main() {Run();LifecycleAndThread();ProjectSaveCallbacks();RealByteQuota();std::printf("storage_saved_lease_tests: %u checks, %u failures\n",checks,failures);return failures?1:0;}
