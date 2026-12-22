// Frozen evaluation ABI: ownership, quotas, immutable reads and admitted calls.
#include "evaluation_store.hpp"
#include <mms/bone_motion_curve.h>
#include "mikumikustudio/frame_limits.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <thread>
#include <utility>

static thread_local int failAfter = -1;
void* operator new(std::size_t bytes) {
    if (failAfter == 0) throw std::bad_alloc();
    if (failAfter > 0) --failAfter;
    if (auto* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace mikumikustudio::plugins;
static unsigned checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (false)
static constexpr uint64_t MiB = 1024ull * 1024;
static constexpr MmsHandle sentinel = 0x123456789abcdef0ull;
static constexpr MmsObjectRef object{{501, 77}, 9};
static constexpr MmsId firstBone{701, 77}, secondBone{702, 77};

template<class T> static T Poison() { T value; std::memset(&value, 0xa5, sizeof(value)); return value; }
template<class T> static bool Unchanged(const T& value) { const auto before = Poison<T>(); return !std::memcmp(&value, &before, sizeof(value)); }
template<class T> static bool HeaderOk(const T& value) { return value.h.size == sizeof(T) && value.h.major == 1 && value.h.minor == 0; }
static MmsEvaluationSourceQueryV1 Query(uint64_t budget = 0) { return {Header<MmsEvaluationSourceQueryV1>(), object, budget, 0, 0}; }
static MmsEvaluationApiV1 Bind(EvaluationStore& store, EvaluationStore::Client& client) { client.owner = &store; return store.Api(client); }
static MmsHandle Create(const MmsEvaluationApiV1& api, uint64_t budget = 0) {
    const auto query = Query(budget); MmsHandle handle = sentinel;
    CHECK(api.createSource(api.context, &query, &handle) == MMS_OK && handle && handle != sentinel);
    return handle;
}
static MmsEvaluationSourceInfoV1 Describe(const MmsEvaluationApiV1& api, MmsHandle handle) {
    auto info = Poison<MmsEvaluationSourceInfoV1>();
    CHECK(api.describeSource(api.context, handle, &info) == MMS_OK && HeaderOk(info));
    return info;
}
static MmsBoneChannelsV1 Channels(float origin, uint32_t bone, double frame) {
    MmsBoneChannelsV1 value{}; value.h = Header<MmsBoneChannelsV1>();
    value.position[0] = origin; value.position[1] = float(frame); value.position[2] = float(bone);
    value.rotation[3] = 1; value.scale[0] = value.scale[4] = value.scale[8] = 1;
    value.flags = frame >= 15 ? MMS_EVALUATION_PHYSICS_DISABLED : 0;
    return value;
}
static std::shared_ptr<const EvaluationData> Data(const MmsEvaluationSourceQueryV1& query,
    float origin = 3, uint64_t bytes = 256, uint64_t revision = 22) {
    auto data = std::make_shared<EvaluationData>();
    data->object = query.object; data->hostRevision = revision; data->retainedBytes = bytes;
    data->bones = {{Header<MmsEvaluationBoneV1>(), firstBone, MMS_EVALUATION_BONE_LOCAL, 0},
        {Header<MmsEvaluationBoneV1>(), secondBone, MMS_EVALUATION_BONE_LOCAL, 0}};
    data->sample = [origin](uint32_t index, double frame, MmsBoneChannelsV1& output) {
        output = Channels(origin, index, frame); return MMS_OK;
    };
    return data;
}

static void BasicAndIsolation() {
    float liveValue = 3; uint64_t revision = 22; const MmsTime playhead{37, 30};
    unsigned captures = 0;
    EvaluationStore store([&](const auto& query, uint64_t budget, auto& output) {
        ++captures; CHECK(budget > 0 && budget <= 64 * MiB);
        output = Data(query, liveValue, 256, revision); return MMS_OK;
    });
    EvaluationStore::Client a, b; const auto api = Bind(store, a), other = Bind(store, b);
    CHECK(HeaderOk(api) && api.context == &a);
    auto caps = Poison<MmsEvaluationCapsV1>();
    CHECK(api.getCapabilities(api.context, &caps) == MMS_OK && HeaderOk(caps));
    CHECK(caps.flags == MMS_EVALUATION_CAP_BONE_CHANNELS && caps.maxSources == 128);
    CHECK(caps.maxSourceBytes == 64 * MiB && caps.maxClientBytes == 128 * MiB && caps.maxTotalBytes == 256 * MiB);
    const auto source = Create(api); const auto info = Describe(api, source);
    CHECK(Same(info.object, object) && info.hostRevision == revision && info.captureId && info.boneCount == 2);
    CHECK(info.flags == MMS_EVALUATION_CAP_BONE_CHANNELS && info.retainedBytes >= 256 && info.retainedBytes <= caps.maxSourceBytes);
    for (uint32_t index = 0; index < 2; ++index) {
        auto bone = Poison<MmsEvaluationBoneV1>();
        CHECK(api.boneAt(api.context, source, index, &bone) == MMS_OK && HeaderOk(bone));
        CHECK(Same(bone.id, index ? secondBone : firstBone) && bone.flags == MMS_EVALUATION_BONE_LOCAL && !bone.reserved);
        auto channels = Poison<MmsBoneChannelsV1>(); const auto expected = Channels(3, index, 7.5);
        const MmsTime time{1, 4};
        CHECK(api.sampleBone(api.context, source, bone.id, time, &channels) == MMS_OK && HeaderOk(channels));
        CHECK(!std::memcmp(&channels, &expected, sizeof(channels)) && time.numerator == 1 && time.denominator == 4);
    }
    auto foreignInfo = Poison<MmsEvaluationSourceInfoV1>(); auto foreignBone = Poison<MmsEvaluationBoneV1>();
    auto foreignSample = Poison<MmsBoneChannelsV1>(); MmsHandle foreignHandle = sentinel;
    CHECK(other.describeSource(other.context, source, &foreignInfo) == MMS_E_NOT_FOUND && Unchanged(foreignInfo));
    CHECK(other.boneAt(other.context, source, 0, &foreignBone) == MMS_E_NOT_FOUND && Unchanged(foreignBone));
    CHECK(other.sampleBone(other.context, source, firstBone, {0, 1}, &foreignSample) == MMS_E_NOT_FOUND && Unchanged(foreignSample));
    CHECK(other.retain(other.context, source, &foreignHandle) == MMS_E_NOT_FOUND && foreignHandle == sentinel);
    CHECK(other.release(other.context, source) == MMS_E_NOT_FOUND);
    MmsHandle retained = 0; CHECK(api.retain(api.context, source, &retained) == MMS_OK && retained != source);
    const auto retainedInfo = Describe(api, retained);
    CHECK(retainedInfo.captureId == info.captureId && retainedInfo.retainedBytes == info.retainedBytes && captures == 1);
    liveValue = 90; ++revision;
    const auto newer = Create(api); const auto newerInfo = Describe(api, newer);
    CHECK(newerInfo.captureId != info.captureId && newerInfo.hostRevision == revision);
    const auto sameRevision = Create(api);
    CHECK(Describe(api, sameRevision).captureId != newerInfo.captureId);
    MmsBoneChannelsV1 oldSample{}, newSample{};
    CHECK(api.sampleBone(api.context, retained, firstBone, {1, 2}, &oldSample) == MMS_OK);
    CHECK(api.sampleBone(api.context, newer, firstBone, {1, 2}, &newSample) == MMS_OK);
    CHECK(oldSample.position[0] == 3 && newSample.position[0] == 90 && oldSample.position[1] == 15);
    CHECK(oldSample.flags == MMS_EVALUATION_PHYSICS_DISABLED && playhead.numerator == 37 && playhead.denominator == 30);
    CHECK(api.release(api.context, source) == MMS_OK && api.release(api.context, source) == MMS_E_NOT_FOUND);
    CHECK(api.sampleBone(api.context, retained, firstBone, {0, 1}, &oldSample) == MMS_OK);
    CHECK(api.release(api.context, retained) == MMS_OK && api.release(api.context, newer) == MMS_OK && api.release(api.context, sameRevision) == MMS_OK);
    CHECK(!store.HasLeases(a) && !store.HasLeases(b));
}

static void InvalidInputs() {
    unsigned calls = 0;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) { ++calls; output = Data(query); return MMS_OK; });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto valid = Query();
    auto rejected = [&](const MmsEvaluationSourceQueryV1* query, MmsResult expected) {
        MmsHandle output = sentinel; CHECK(api.createSource(api.context, query, &output) == expected && output == sentinel);
    };
    CHECK(api.getCapabilities(api.context, nullptr) == MMS_E_ARGUMENT);
    rejected(nullptr, MMS_E_ARGUMENT);
    CHECK(api.createSource(api.context, &valid, nullptr) == MMS_E_ARGUMENT);
    auto query = valid; query.h.size = sizeof(query) - 1; rejected(&query, MMS_E_ARGUMENT);
    query = valid; query.h.major = 2; rejected(&query, MMS_E_ARGUMENT);
    query = valid; query.h.minor = 1; rejected(&query, MMS_E_ARGUMENT);
    query = valid; query.flags = 1; rejected(&query, MMS_E_ARGUMENT);
    query = valid; query.reserved = 1; rejected(&query, MMS_E_ARGUMENT);
    query = valid; query.object.id = {}; rejected(&query, MMS_E_ARGUMENT);
    query = valid; query.object.generation = 0; rejected(&query, MMS_E_ARGUMENT);
    CHECK(calls == 0 && !store.HasLeases(client));
    const auto source = Create(api);
    CHECK(api.describeSource(api.context, source, nullptr) == MMS_E_ARGUMENT);
    CHECK(api.boneAt(api.context, source, 0, nullptr) == MMS_E_ARGUMENT);
    CHECK(api.sampleBone(api.context, source, firstBone, {0, 1}, nullptr) == MMS_E_ARGUMENT);
    CHECK(api.retain(api.context, source, nullptr) == MMS_E_ARGUMENT);
    for (MmsHandle bad : {MmsHandle(0), sentinel}) {
        auto info = Poison<MmsEvaluationSourceInfoV1>(); auto bone = Poison<MmsEvaluationBoneV1>();
        auto sample = Poison<MmsBoneChannelsV1>(); MmsHandle retained = sentinel;
        CHECK(api.describeSource(api.context, bad, &info) == MMS_E_NOT_FOUND && Unchanged(info));
        CHECK(api.boneAt(api.context, bad, 0, &bone) == MMS_E_NOT_FOUND && Unchanged(bone));
        CHECK(api.sampleBone(api.context, bad, firstBone, {0, 1}, &sample) == MMS_E_NOT_FOUND && Unchanged(sample));
        CHECK(api.retain(api.context, bad, &retained) == MMS_E_NOT_FOUND && retained == sentinel);
        CHECK(api.release(api.context, bad) == MMS_E_NOT_FOUND);
    }
    for (uint32_t index : {2u, UINT32_MAX}) {
        auto bone = Poison<MmsEvaluationBoneV1>();
        CHECK(api.boneAt(api.context, source, index, &bone) == MMS_E_NOT_FOUND && Unchanged(bone));
    }
    auto sample = Poison<MmsBoneChannelsV1>();
    CHECK(api.sampleBone(api.context, source, {999, 77}, {0, 1}, &sample) == MMS_E_NOT_FOUND && Unchanged(sample));
    for (const MmsTime time : std::array<MmsTime, 4>{{{0, 0}, {-1, 1}, {INT64_MAX, 1}, {2147483647, 30}}}) {
        CHECK(api.sampleBone(api.context, source, firstBone, time, &sample) == MMS_E_ARGUMENT && Unchanged(sample));
    }
    MmsResult workerResult = MMS_OK; MmsHandle workerOutput = sentinel;
    std::thread worker([&] { workerResult = api.createSource(api.context, &valid, &workerOutput); }); worker.join();
    CHECK(workerResult == MMS_E_THREAD && workerOutput == sentinel && calls == 1);
    CHECK(api.release(api.context, source) == MMS_OK);
}

static void UnsupportedBones() {
    for (uint32_t flags : {MMS_EVALUATION_BONE_EXTERNAL_PARENT, MMS_EVALUATION_BONE_DERIVED}) {
        unsigned sampled = 0;
        EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
            auto data = std::make_shared<EvaluationData>(*Data(query)); data->bones[0].flags = flags;
            data->sample = [&](uint32_t, double, MmsBoneChannelsV1&) { ++sampled; return MMS_OK; };
            output = data; return MMS_OK;
        });
        EvaluationStore::Client client; const auto api = Bind(store, client); const auto source = Create(api);
        auto sample = Poison<MmsBoneChannelsV1>(); MmsEvaluationBoneV1 bone{};
        CHECK(api.boneAt(api.context, source, 0, &bone) == MMS_OK && bone.flags == flags);
        CHECK(api.sampleBone(api.context, source, firstBone, {0, 1}, &sample) == MMS_E_UNSUPPORTED && Unchanged(sample) && sampled == 0);
        CHECK(api.release(api.context, source) == MMS_OK);
    }
}

static void InvalidCapturedData() {
    unsigned mode = 0;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
        auto data = std::make_shared<EvaluationData>(*Data(query));
        switch (mode) {
        case 0: data->object.id.lo += 1; break;
        case 1: data->object.generation += 1; break;
        case 2: data->bones[0].id = {}; break;
        case 3: data->bones[1].id = data->bones[0].id; break;
        case 4: data->bones[0].h.size -= 1; break;
        case 5: data->bones[0].h.major = 2; break;
        case 6: data->bones[0].h.minor = 1; break;
        case 7: data->bones[0].reserved = 1; break;
        case 8: data->bones[0].flags = 0x80000000u; break;
        case 9: data->sample = {}; break;
        }
        output = data; return MMS_OK;
    });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto query = Query();
    for (mode = 0; mode < 10; ++mode) {
        MmsHandle handle = sentinel;
        CHECK(api.createSource(api.context, &query, &handle) == (mode == 9 ? MMS_E_FAILED : MMS_E_ARGUMENT));
        CHECK(handle == sentinel && !store.HasLeases(client));
    }
    mode = 10; const auto valid = Create(api); CHECK(api.release(api.context, valid) == MMS_OK);
}

static void Quotas() {
    // Calibrate store overhead above the verifiable data-capacity floor. That
    // floor can grow when optional channels are added to EvaluationData.
    const auto fixture = Data(Query());
    uint64_t reportedBytes = sizeof(EvaluationData) +
        fixture->bones.capacity() * sizeof(MmsEvaluationBoneV1) +
        fixture->morphs.capacity() * sizeof(MmsEvaluationMorphV1);
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) { output = Data(query, 3, reportedBytes); return MMS_OK; });
    std::array<EvaluationStore::Client, 9> clients;
    std::array<MmsEvaluationApiV1, 9> apis;
    for (unsigned i = 0; i < apis.size(); ++i) apis[i] = Bind(store, clients[i]);
    const auto calibration = Create(apis[0]); const auto calibrationInfo = Describe(apis[0], calibration);
    CHECK(calibrationInfo.retainedBytes >= reportedBytes);
    const uint64_t overhead = calibrationInfo.retainedBytes - reportedBytes;
    CHECK(apis[0].release(apis[0].context, calibration) == MMS_OK);
    auto query = Query(calibrationInfo.retainedBytes - 1); MmsHandle failed = sentinel;
    CHECK(apis[0].createSource(apis[0].context, &query, &failed) == MMS_E_MEMORY && failed == sentinel);
    const auto exact = Create(apis[0], calibrationInfo.retainedBytes);
    CHECK(Describe(apis[0], exact).retainedBytes == calibrationInfo.retainedBytes);
    CHECK(apis[0].release(apis[0].context, exact) == MMS_OK);
    CHECK(overhead < 64 * MiB); reportedBytes = 64 * MiB - overhead;
    const auto one = Create(apis[0]), two = Create(apis[0]);
    CHECK(Describe(apis[0], one).retainedBytes == 64 * MiB);
    query = Query(); failed = sentinel;
    CHECK(apis[0].createSource(apis[0].context, &query, &failed) == MMS_E_MEMORY && failed == sentinel);
    MmsHandle retained = 0; CHECK(apis[0].retain(apis[0].context, one, &retained) == MMS_OK);
    CHECK(apis[0].release(apis[0].context, one) == MMS_OK);
    CHECK(apis[0].createSource(apis[0].context, &query, &failed) == MMS_E_MEMORY && failed == sentinel);
    const auto three = Create(apis[1]), four = Create(apis[1]);
    CHECK(apis[2].createSource(apis[2].context, &query, &failed) == MMS_E_MEMORY && failed == sentinel);
    CHECK(apis[0].release(apis[0].context, retained) == MMS_OK);
    const auto replacement = Create(apis[2]);
    CHECK(apis[0].release(apis[0].context, two) == MMS_OK);
    CHECK(apis[1].release(apis[1].context, three) == MMS_OK && apis[1].release(apis[1].context, four) == MMS_OK);
    CHECK(apis[2].release(apis[2].context, replacement) == MMS_OK);
    ++reportedBytes;
    CHECK(apis[0].createSource(apis[0].context, &query, &failed) == MMS_E_MEMORY && failed == sentinel);
    reportedBytes = 256;
    std::array<std::array<MmsHandle, 128>, 8> handles{};
    for (unsigned c = 0; c < handles.size(); ++c) {
        handles[c][0] = Create(apis[c]);
        for (unsigned i = 1; i < handles[c].size(); ++i)
            CHECK(apis[c].retain(apis[c].context, handles[c][0], &handles[c][i]) == MMS_OK && handles[c][i] != handles[c][0]);
        failed = sentinel;
        CHECK(apis[c].retain(apis[c].context, handles[c][0], &failed) == MMS_E_BUSY && failed == sentinel);
    }
    failed = sentinel;
    CHECK(apis[8].createSource(apis[8].context, &query, &failed) == MMS_E_BUSY && failed == sentinel);
    CHECK(apis[0].release(apis[0].context, handles[0][127]) == MMS_OK); handles[0][127] = 0;
    const auto globalReplacement = Create(apis[8]); CHECK(apis[8].release(apis[8].context, globalReplacement) == MMS_OK);
    for (unsigned c = 0; c < handles.size(); ++c) {
        for (auto h : handles[c]) if (h) CHECK(apis[c].release(apis[c].context, h) == MMS_OK);
        CHECK(!store.HasLeases(clients[c]));
    }
}

struct Gate {
    std::mutex mutex; std::condition_variable cv; bool entered = false, proceed = false;
    void Pause() { std::unique_lock<std::mutex> lock(mutex); entered = true; cv.notify_all(); cv.wait(lock, [&] { return proceed; }); }
    bool Wait() { std::unique_lock<std::mutex> lock(mutex); return cv.wait_for(lock, std::chrono::seconds(10), [&] { return entered; }); }
    void Open() { std::lock_guard<std::mutex> lock(mutex); proceed = true; cv.notify_all(); }
};
static void AdmittedReadAndRetirement() {
    Gate gate;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
        auto data = std::make_shared<EvaluationData>(*Data(query));
        data->sample = [&](uint32_t index, double frame, auto& value) { gate.Pause(); value = Channels(3, index, frame); return MMS_OK; };
        output = data; return MMS_OK;
    });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto source = Create(api);
    MmsResult result = MMS_E_FAILED; auto sample = Poison<MmsBoneChannelsV1>();
    std::thread worker([&] { result = api.sampleBone(api.context, source, firstBone, {1, 4}, &sample); });
    CHECK(gate.Wait()); store.Retire(client); CHECK(store.HasLeases(client));
    CHECK(api.release(api.context, source) == MMS_OK && store.HasLeases(client));
    auto caps = Poison<MmsEvaluationCapsV1>(); auto info = Poison<MmsEvaluationSourceInfoV1>(); auto bone = Poison<MmsEvaluationBoneV1>();
    auto refused = Poison<MmsBoneChannelsV1>(); MmsHandle handle = sentinel; const auto query = Query();
    CHECK(api.getCapabilities(api.context, &caps) == MMS_E_NOT_READY && Unchanged(caps));
    CHECK(api.createSource(api.context, &query, &handle) == MMS_E_NOT_READY && handle == sentinel);
    CHECK(api.describeSource(api.context, source, &info) == MMS_E_NOT_READY && Unchanged(info));
    CHECK(api.boneAt(api.context, source, 0, &bone) == MMS_E_NOT_READY && Unchanged(bone));
    CHECK(api.sampleBone(api.context, source, firstBone, {0, 1}, &refused) == MMS_E_NOT_READY && Unchanged(refused));
    CHECK(api.retain(api.context, source, &handle) == MMS_E_NOT_READY && handle == sentinel);
    gate.Open(); worker.join();
    CHECK(result == MMS_OK && sample.position[1] == 7.5f && !store.HasLeases(client));
    store.Retire(client); CHECK(!store.HasLeases(client));
}

static void CaptureReentryAndRetirement() {
    EvaluationStore::Client client; MmsEvaluationApiV1 api{}; MmsResult nested = MMS_OK;
    MmsHandle nestedOutput = sentinel; bool retireDuringCapture = false, pinned = false;
    EvaluationStore* owner = nullptr;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
        pinned = owner->HasLeases(client);
        nested = api.createSource(api.context, &query, &nestedOutput);
        if (retireDuringCapture) { owner->Retire(client); pinned = pinned && owner->HasLeases(client); }
        output = Data(query); return MMS_OK;
    });
    owner = &store; api = Bind(store, client);
    const auto source = Create(api);
    CHECK(nested == MMS_E_BUSY && nestedOutput == sentinel && pinned);
    CHECK(api.release(api.context, source) == MMS_OK);
    retireDuringCapture = true; const auto query = Query(); MmsHandle refused = sentinel;
    CHECK(api.createSource(api.context, &query, &refused) == MMS_E_NOT_READY && refused == sentinel);
    CHECK(pinned && !store.HasLeases(client));
}

static void ParallelReadsAndQueries() {
    EvaluationStore store([](const auto& query, uint64_t, auto& output) { output = Data(query); return MMS_OK; });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto source = Create(api);
    const auto initial = Describe(api, source); std::atomic<unsigned> failures{0};
    std::array<std::thread, 4> workers;
    for (auto& worker : workers) worker = std::thread([&] {
        for (unsigned i = 0; i < 250; ++i) {
            MmsHandle retained = 0; MmsEvaluationSourceInfoV1 info{}; MmsBoneChannelsV1 sample{};
            if (api.retain(api.context, source, &retained) != MMS_OK) { ++failures; continue; }
            if (api.describeSource(api.context, retained, &info) != MMS_OK || info.captureId != initial.captureId ||
                api.sampleBone(api.context, retained, secondBone, {1, 4}, &sample) != MMS_OK ||
                sample.position[1] != 7.5f || sample.position[2] != 1) ++failures;
            if (api.release(api.context, retained) != MMS_OK) ++failures;
        }
    });
    for (unsigned i = 0; i < 1000; ++i) {
        // Do not call Bind here: owner is immutable after publication.
        const auto queried = store.Api(client);
        CHECK(queried.context == api.context && client.owner == &store && queried.sampleBone == api.sampleBone);
    }
    for (auto& worker : workers) worker.join();
    CHECK(failures == 0 && api.release(api.context, source) == MMS_OK && !store.HasLeases(client));
}

static void NoAllocationReadsAndRetainedRetirement() {
    EvaluationStore store([](const auto& query, uint64_t, auto& output) { output = Data(query); return MMS_OK; });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto source = Create(api);
    MmsEvaluationCapsV1 caps{}; MmsEvaluationSourceInfoV1 info{}; MmsEvaluationBoneV1 bone{}; MmsBoneChannelsV1 sample{};
    failAfter = 0;
    const auto capResult = api.getCapabilities(api.context, &caps);
    const auto infoResult = api.describeSource(api.context, source, &info);
    const auto boneResult = api.boneAt(api.context, source, 0, &bone);
    const auto sampleResult = api.sampleBone(api.context, source, firstBone, {2147483646, 30}, &sample);
    failAfter = -1;
    CHECK(capResult == MMS_OK && infoResult == MMS_OK && boneResult == MMS_OK && sampleResult == MMS_OK);
    CHECK(sample.position[1] == float(2147483646.0));
    MmsHandle retained = 0; CHECK(api.retain(api.context, source, &retained) == MMS_OK);
    store.Retire(client); CHECK(store.HasLeases(client));
    CHECK(api.release(api.context, source) == MMS_OK && store.HasLeases(client));
    CHECK(api.release(api.context, retained) == MMS_OK && !store.HasLeases(client));
}

static void ExactRationalTime() {
    double receivedFrame = -1; unsigned sampled = 0;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
        auto data = std::make_shared<EvaluationData>(*Data(query));
        data->sample = [&](uint32_t index, double frame, auto& value) {
            receivedFrame = frame; ++sampled; value = Channels(3, index, frame); return MMS_OK;
        };
        output = data; return MMS_OK;
    });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto source = Create(api);
    auto sample = Poison<MmsBoneChannelsV1>();
    // Normalize the integer fraction before conversion: casting the numerator
    // first loses its low bit and can send an exact key into interpolation.
    const MmsTime third{9007199254740993ll, 27021597764222979ull};
    CHECK(api.sampleBone(api.context, source, firstBone, third, &sample) == MMS_OK);
    CHECK(sampled == 1 && receivedFrame == 10.0 && sample.position[1] == 10.f);
    CHECK(third.numerator == 9007199254740993ll && third.denominator == 27021597764222979ull);
    sample = Poison<MmsBoneChannelsV1>();
    // The exact frame is 2147483646 + 1e-9, even though double rounding can
    // make it equal the last allowed frame. Reject before floating conversion.
    const MmsTime beyondLast{2147483646000000001ll, 30000000000ull};
    CHECK(api.sampleBone(api.context, source, firstBone, beyondLast, &sample) == MMS_E_ARGUMENT);
    CHECK(Unchanged(sample) && sampled == 1 && receivedFrame == 10.0);
    CHECK(api.release(api.context, source) == MMS_OK && !store.HasLeases(client));
}

static void ConcurrentLastReferenceSettlement() {
    struct PairGate {
        std::mutex mutex; std::condition_variable cv; unsigned entered = 0; bool proceed = false;
        void Reset() { std::lock_guard<std::mutex> lock(mutex); entered = 0; proceed = false; }
        void Pause() {
            std::unique_lock<std::mutex> lock(mutex); ++entered; cv.notify_all();
            cv.wait(lock, [&] { return proceed; });
        }
        bool WaitForBoth() {
            std::unique_lock<std::mutex> lock(mutex);
            return cv.wait_for(lock, std::chrono::seconds(10), [&] { return entered == 2; });
        }
        void Open() { std::lock_guard<std::mutex> lock(mutex); proceed = true; cv.notify_all(); }
    } gate;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
        auto data = std::make_shared<EvaluationData>(*Data(query));
        data->sample = [&](uint32_t index, double frame, auto& value) {
            gate.Pause(); value = Channels(3, index, frame); return MMS_OK;
        };
        output = data; return MMS_OK;
    });
    EvaluationStore::Client client; const auto api = Bind(store, client);
    for (unsigned repetition = 0; repetition < 128; ++repetition) {
        gate.Reset(); const auto source = Create(api);
        std::array<MmsResult, 2> results{MMS_E_FAILED, MMS_E_FAILED};
        std::array<MmsBoneChannelsV1, 2> output{};
        std::array<std::thread, 2> workers;
        for (unsigned i = 0; i < workers.size(); ++i) workers[i] = std::thread([&, i] {
            results[i] = api.sampleBone(api.context, source, i ? secondBone : firstBone, {1, 4}, &output[i]);
        });
        CHECK(gate.WaitForBoth());
        CHECK(api.release(api.context, source) == MMS_OK && store.HasLeases(client));
        // Both active samples now own the last references. Releasing their
        // pins concurrently must charge back the source exactly once.
        gate.Open(); for (auto& worker : workers) worker.join();
        for (unsigned i = 0; i < results.size(); ++i) {
            CHECK(results[i] == MMS_OK && output[i].position[1] == 7.5f && output[i].position[2] == float(i));
        }
        CHECK(client.bytes == 0 && client.active == 0 && client.handles == 0 && !store.HasLeases(client));
    }
}

static void ExceptionsAndAllocationAtomicity() {
    unsigned mode = 0;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) -> MmsResult {
        if (mode == 1) throw std::bad_alloc();
        if (mode == 2) throw std::runtime_error("capture failure");
        if (mode == 3) return MMS_E_BUSY;
        if (mode == 4) return MMS_OK; // Missing result is never a successful capture.
        auto data = std::make_shared<EvaluationData>(*Data(query));
        if (mode == 5) data->sample = [](uint32_t, double, auto& out) -> MmsResult { out = Channels(99, 0, 0); throw std::bad_alloc(); };
        if (mode == 6) data->sample = [](uint32_t, double, auto& out) -> MmsResult { out = Channels(99, 0, 0); throw std::runtime_error("sample failure"); };
        if (mode == 7) data->sample = [](uint32_t, double, auto& out) -> MmsResult { out = Channels(99, 0, 0); return MMS_E_UNSUPPORTED; };
        output = data; return MMS_OK;
    });
    EvaluationStore::Client client; const auto api = Bind(store, client); const auto query = Query();
    for (mode = 1; mode <= 4; ++mode) {
        const MmsResult expected[] = {MMS_OK, MMS_E_MEMORY, MMS_E_FAILED, MMS_E_BUSY, MMS_E_FAILED};
        MmsHandle handle = sentinel;
        CHECK(api.createSource(api.context, &query, &handle) == expected[mode] && handle == sentinel && !store.HasLeases(client));
    }
    for (mode = 5; mode <= 7; ++mode) {
        const auto source = Create(api); auto out = Poison<MmsBoneChannelsV1>();
        const auto expected = mode == 5 ? MMS_E_MEMORY : mode == 6 ? MMS_E_FAILED : MMS_E_UNSUPPORTED;
        CHECK(api.sampleBone(api.context, source, firstBone, {0, 1}, &out) == expected && Unchanged(out));
        CHECK(api.release(api.context, source) == MMS_OK && !store.HasLeases(client));
    }
    mode = 0; bool success = false; unsigned failedAllocations = 0;
    for (int limit = 0; limit < 256; ++limit) {
        MmsHandle handle = sentinel; failAfter = limit;
        const auto result = api.createSource(api.context, &query, &handle); failAfter = -1;
        if (result == MMS_OK) { CHECK(api.release(api.context, handle) == MMS_OK); success = true; break; }
        CHECK(result == MMS_E_MEMORY && handle == sentinel && !store.HasLeases(client)); ++failedAllocations;
    }
    CHECK(success && failedAllocations > 0);
    const auto source = Create(api); const auto before = Describe(api, source); success = false;
    for (int limit = 0; limit < 32; ++limit) {
        MmsHandle retained = sentinel; failAfter = limit;
        const auto result = api.retain(api.context, source, &retained); failAfter = -1;
        if (result == MMS_OK) { CHECK(api.release(api.context, retained) == MMS_OK); success = true; break; }
        CHECK(result == MMS_E_MEMORY && retained == sentinel);
        const auto after = Describe(api, source); CHECK(after.captureId == before.captureId && after.retainedBytes == before.retainedBytes);
    }
    CHECK(success && api.release(api.context, source) == MMS_OK && !store.HasLeases(client));
}

static void PositiveBoneCurveAdmission() {
    namespace ac = mikumikustudio::animation_curve;
    using Tracks = std::array<ac::Track, MMS_BONE_CURVE_AXIS_COUNT>;
    auto tracks = std::make_shared<Tracks>();
    for (auto& lane : *tracks) lane.keys.emplace_back();
    auto& lane = (*tracks)[4];
    lane.keys.clear();
    for (int i = 0; i < 35; ++i) {
        constexpr ac::Interpolation modes[]{ac::Interpolation::Linear, ac::Interpolation::Step, ac::Interpolation::Bezier};
        lane.keys.push_back({3*i, 720.03125 + i, -.25, .125, .375, .5, modes[i%3], ac::Tangent(i%5)});
    }
    (*tracks)[8].discrete = true;
    std::function<void()> during;
    EvaluationStore store([&](const auto& query, uint64_t, auto& output) {
        auto data = std::make_shared<EvaluationData>(*Data(query));
        data->boneCurves = [&, captured = tracks](uint32_t index, bool& quaternion) -> const Tracks* {
            if (during) during();
            quaternion = index == 1;
            return index == 1 ? captured.get() : nullptr;
        };
        output = std::move(data);
        return MMS_OK;
    });
    EvaluationStore::Client client, other;
    const auto api = Bind(store, client), foreign = Bind(store, other);
    const auto source = Create(api);
    constexpr MmsString describe{MMS_EVALUATION_DATA_BONE_CURVES, sizeof(MMS_EVALUATION_DATA_BONE_CURVES)-1};
    constexpr MmsString read{MMS_EVALUATION_DATA_BONE_CURVE_KEYS, sizeof(MMS_EVALUATION_DATA_BONE_CURVE_KEYS)-1};
    MmsBoneCurveInfoV1 info{Header<MmsBoneCurveInfoV1>()};
    CHECK(api.queryData(api.context, source, 0, describe, nullptr, 0) == MMS_OK);
    CHECK(api.queryData(api.context, source, 0, describe, &info, sizeof(info)) == MMS_OK &&
        Same(info.bone, firstBone) && !info.flags && !info.keyCounts[0]);
    CHECK(api.queryData(api.context, source, 0, read, nullptr, 0) == MMS_E_UNSUPPORTED);
    CHECK(api.queryData(api.context, source, 1, read, nullptr, 0) == MMS_OK);
    CHECK(api.queryData(api.context, source, 1, describe, &info, sizeof(info)) == MMS_OK &&
        Same(info.bone, secondBone) && info.keyCounts[4] == 35 && info.keyCounts[8] == 1 &&
        info.flags == (MMS_BONE_CURVE_AUTHORED | MMS_BONE_CURVE_QUATERNION |
            (1u << (MMS_BONE_CURVE_DISCRETE_SHIFT+8))));
    MmsBoneCurvePageV1 page{Header<MmsBoneCurvePageV1>(), secondBone, 4};
    const auto query = [&] { return api.queryData(api.context, source, 1, read, &page, sizeof(page)); };
    failAfter = 0;
    const auto rc = query();
    failAfter = -1;
    CHECK(rc == MMS_OK && page.keyCount == 32 && page.totalKeys == 35);
    for (unsigned i = 0; i < 32; ++i) {
        const auto& k = page.keys[i];
        CHECK(k.frame == int(3*i) && k.tangent == i%5 && k.interpolation == i%3 && !k.reserved &&
              k.value == 720.03125+i && k.inSlope == -.25 && k.outSlope == .125 &&
              k.inWeight == .375 && k.outWeight == .5);
    }
    page.firstKey = 32;
    const MmsBoneCurveKeyV1 zero{};
    CHECK(query() == MMS_OK && page.keyCount == 3 && page.keys[2].frame == 102 &&
          !std::memcmp(&page.keys[3], &zero, sizeof(zero)));
    page.firstKey = 35;
    CHECK(query() == MMS_OK && !page.keyCount && page.totalKeys == 35);
    const auto refuse = [&](MmsResult expected) {
        const auto saved = page;
        CHECK(query() == expected && !std::memcmp(&page, &saved, sizeof(page)));
    };
    page.firstKey = UINT32_MAX;
    refuse(MMS_E_ARGUMENT);
    page.firstKey = 32;
    page.axis = 9;
    refuse(MMS_E_ARGUMENT);
    page.axis = 4;
    page.bone = firstBone;
    refuse(MMS_E_STALE);
    page.bone = secondBone;
    page.h.minor = 1;
    refuse(MMS_E_VERSION);
    page.h = Header<MmsBoneCurvePageV1>();
    const auto saved = page;
    CHECK(api.queryData(api.context, source, 2, read, &page, sizeof(page)) == MMS_E_NOT_FOUND);
    CHECK(foreign.queryData(foreign.context, source, 1, read, &page, sizeof(page)) == MMS_E_NOT_FOUND);
    CHECK(api.queryData(api.context, source, 1, describe, &page, sizeof(page)) == MMS_E_ARGUMENT);
    CHECK(!std::memcmp(&saved, &page, sizeof(page)));
    // Invalid data at the page boundary or the final row cannot publish a prefix.
    lane.keys[31].outWeight = .75;
    refuse(MMS_E_FAILED);
    lane.keys[31].outWeight = .5;
    lane.keys[34].tangent = ac::Tangent(9);
    refuse(MMS_E_FAILED);
    lane.keys[34].tangent = ac::Tangent::Automatic;
    during = [] { throw std::bad_alloc(); };
    refuse(MMS_E_MEMORY);
    std::weak_ptr<Tracks> alive = tracks;
    tracks.reset();
    during = [&] {
        CHECK(api.release(api.context, source) == MMS_OK);
        CHECK(store.HasLeases(client) && !alive.expired());
    };
    CHECK(query() == MMS_OK && page.keyCount == 3 && page.keys[2].frame == 102);
    CHECK(!store.HasLeases(client) && alive.expired());
    refuse(MMS_E_NOT_FOUND);
}

static void SignedBoneValueAdmission() {
    EvaluationStore store([](const auto& query, uint32_t channel, uint64_t, auto& output) {
        if (channel != kEvaluationBoneMotion) { output = Data(query); return MMS_OK; }
        auto motion = std::make_shared<BoneMotionData>();
        motion->tracks = {{Header<MmsBoneMotionTrackV1>(), firstBone, 0, 1},
                          {Header<MmsBoneMotionTrackV1>(), secondBone, 1, 2}};
        for (int frame : {0, -12, 0}) motion->keys.push_back({Header<MmsBoneMotionKeyV1>(), frame});
        motion->info.trackCount = 2;
        motion->info.keyCount = 3;
        auto data = std::make_shared<EvaluationData>();
        data->channels = channel;
        data->object = query.object;
        data->motion = std::move(motion);
        output = std::move(data);
        return MMS_OK;
    }, MMS_EVALUATION_CAP_BONE_CHANNELS | kEvaluationBoneMotion);
    EvaluationStore::Client client, foreign;
    const auto api = Bind(store, client), other = Bind(store, foreign);
    const auto query = Query();
    MmsHandle source = 0;
    CHECK(api.createBoneMotionSource(api.context, &query, &source) == MMS_OK);
    const auto model = Create(api);
    constexpr MmsString id{MMS_EVALUATION_DATA_SIGNED_BONE_VALUES, sizeof(MMS_EVALUATION_DATA_SIGNED_BONE_VALUES)-1};
    auto value = Poison<MmsSignedBoneValuesV1>();
    value.h = Header<MmsSignedBoneValuesV1>();
    const auto saved = value;
    CHECK(api.queryData(api.context, source, 1, id, nullptr, 0) == MMS_OK);
    CHECK(api.queryData(api.context, source, 1, id, nullptr, sizeof(value)) == MMS_E_ARGUMENT);
    CHECK(api.queryData(api.context, source, 1, id, &value, sizeof(value)-1) == MMS_E_ARGUMENT);
    CHECK(api.queryData(api.context, source, 1, {id.data, id.bytes+1}, &value, sizeof(value)) == MMS_E_UNSUPPORTED);
    CHECK(api.queryData(api.context, source, 0, id, &value, sizeof(value)) == MMS_E_UNSUPPORTED);
    CHECK(api.queryData(api.context, source, 2, id, nullptr, 0) == MMS_E_UNSUPPORTED);
    CHECK(api.queryData(api.context, source, UINT32_MAX, id, &value, sizeof(value)) == MMS_E_NOT_FOUND);
    CHECK(api.queryData(api.context, model, 1, id, &value, sizeof(value)) == MMS_E_UNSUPPORTED);
    CHECK(other.queryData(other.context, source, 1, id, &value, sizeof(value)) == MMS_E_NOT_FOUND);
    CHECK(!std::memcmp(&saved, &value, sizeof(value)));
    value.h.minor = 1;
    CHECK(api.queryData(api.context, source, 1, id, &value, sizeof(value)) == MMS_E_VERSION);
    value.h = Header<MmsHeader>();
    CHECK(api.queryData(api.context, source, 1, id, &value, sizeof(MmsHeader)) == MMS_E_ARGUMENT);
    value.h = saved.h;
    CHECK(!std::memcmp(&saved, &value, sizeof(value)));
    failAfter = 0;
    const auto result = api.queryData(api.context, source, 1, id, &value, sizeof(value));
    failAfter = -1;
    const MmsSignedBoneValuesV1 expected{Header<MmsSignedBoneValuesV1>(), secondBone, 1, -12};
    CHECK(result == MMS_OK && !std::memcmp(&expected, &value, sizeof(value)));
    CHECK(api.release(api.context, source) == MMS_OK);
    CHECK(api.queryData(api.context, source, 1, id, &value, sizeof(value)) == MMS_E_NOT_FOUND);
    CHECK(api.release(api.context, model) == MMS_OK);
    store.Retire(client);
    CHECK(api.queryData(api.context, source, 1, id, &value, sizeof(value)) == MMS_E_NOT_READY);
    CHECK(!std::memcmp(&expected, &value, sizeof(value)));
}

static void CameraMotionWriteAdmission() {
    unsigned writes = 0;
    std::function<void()> nested;
    EvaluationStore store([](const auto& query, uint32_t channel, uint64_t, auto& output) {
        if (channel == MMS_EVALUATION_CAP_BONE_CHANNELS) {
            output = Data(query);
        } else {
            auto motion = std::make_shared<CameraMotionData>();
            motion->keys.resize(1);
            motion->info.keyCount = 1;
            motion->info.sceneGeneration = 42;
            auto data = std::make_shared<EvaluationData>();
            data->channels = channel;
            data->cameraMotion = std::move(motion);
            output = std::move(data);
        }
        return MMS_OK;
    }, MMS_EVALUATION_CAP_BONE_CHANNELS | kEvaluationCameraMotion, {}, {}, {}, {}, {}, {},
        [&](const CameraMotionData& source, const MmsCameraMotionReplaceV1& edit) {
            ++writes;
            CHECK(source.info.sceneGeneration == 42 && source.keys.size() == 1);
            CHECK(edit.firstFrame == -4 && edit.lastFrame == -2 && !edit.keys.count);
            nested();
            return MMS_E_STALE;
        });
    EvaluationStore::Client client, foreign;
    const auto prefix = Bind(store, client);
    Bind(store, foreign);
    const auto api = store.Api(client), other = store.Api(foreign);
    const auto& header = api.h;
    CHECK(header.major == 1 && header.minor == 0 && header.size == sizeof(api));
    CHECK(store.SupportsCameraMotionWrite());
    const auto model = Create(prefix);
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    MmsHandle camera = 0;
    CHECK(api.createCameraMotionSource(prefix.context, &query, &camera) == MMS_OK);
    const MmsCameraMotionReplaceV1 edit{Header<MmsCameraMotionReplaceV1>(), -4, -2,
        {nullptr, 0, sizeof(MmsCameraMotionKeyV1), 1}};
    CHECK(api.replaceSignedCameraMotionRange(prefix.context, model, &edit) == MMS_E_UNSUPPORTED);
    CHECK(other.replaceSignedCameraMotionRange(&foreign, camera, &edit) == MMS_E_NOT_FOUND);
    auto invalid = edit;
    ++invalid.keys.stride;
    CHECK(api.replaceSignedCameraMotionRange(prefix.context, camera, &invalid) == MMS_E_ARGUMENT);
    invalid = edit;
    ++invalid.keys.count;
    CHECK(api.replaceSignedCameraMotionRange(prefix.context, camera, &invalid) == MMS_E_ARGUMENT);
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = api.replaceSignedCameraMotionRange(prefix.context, camera, &edit); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && !writes);
    nested = [&] {
        CHECK(api.replaceSignedCameraMotionRange(prefix.context, camera, &edit) == MMS_E_BUSY);
        CHECK(prefix.release(prefix.context, camera) == MMS_OK);
        CHECK(store.HasLeases(client));
    };
    CHECK(api.replaceSignedCameraMotionRange(prefix.context, camera, &edit) == MMS_E_STALE && writes == 1);
    CHECK(api.replaceSignedCameraMotionRange(prefix.context, camera, &edit) == MMS_E_NOT_FOUND);
    CHECK(prefix.release(prefix.context, model) == MMS_OK && !store.HasLeases(client));
}

static void CameraMotionSampleAdmission() {
    namespace frames = mikumikustudio::frame_limits;
    bool useOverride = false;
    unsigned authorEdits = 0;
    unsigned positiveEdits = 0;
    EvaluationStore store([&](const auto& query, uint32_t channel, uint64_t, auto& out) {
        if (channel != kEvaluationCameraMotion) { out = Data(query); return MMS_OK; }
        auto motion = std::make_shared<CameraMotionData>();
        motion->withAuthors = query.flags == kCaptureCameraSampling;
        motion->playbackCurveOverride = useOverride;
        motion->keys.resize(4);
        motion->info.keyCount = 4;
        const int32_t frames[]{-2, -1, 0, 1};
        for (unsigned i = 0; i < 4; ++i) {
            auto& key = motion->keys[i];
            key.frame = frames[i]; key.position[0] = double(i) * 10;
            key.orthographic = i & 1;
            key.fovDegrees = 45;
        }
        motion->keys[2].flags = MMS_MOTION_KEY_NATIVE_CONTROLS;
        motion->keys[3].flags = MMS_MOTION_KEY_NATIVE_CONTROLS;
        motion->keys[3].parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
        motion->keys[3].parentModel = {{17, 18}, 7};
        motion->keys[3].parentBone = {51, 52};
        if (query.flags == kCaptureCameraSampling && useOverride) {
            motion->sampleAuthors = [](const CameraSamplePoint& point, MmsCameraMotionSampleV1& out) -> MmsResult {
                if (point.left.frame == point.right.frame || point.right.frame == 0) return MMS_E_NOT_FOUND;
                CHECK(point.left.frame == -2 && point.right.frame == -1 && point.floor == -2);
                CHECK(point.SampleRegistered(out) == MMS_OK);
                if (point.Frame() == -1.25) return MMS_E_FAILED;
                CHECK(point.Frame() == -1.5 && out.position[0] == 5);
                out.position[0] = 135;
                return MMS_OK;
            };
        }
        auto result = std::make_shared<EvaluationData>();
        result->channels = channel;
        result->cameraMotion = std::move(motion);
        out = std::move(result);
        return MMS_OK;
    }, kEvaluationCameraMotion | MMS_EVALUATION_CAP_BONE_CHANNELS, {}, {}, {}, {}, {}, {},
        [](const CameraMotionData&, const MmsCameraMotionReplaceV1&) { return MMS_E_UNSUPPORTED; },
        [&](const CameraMotionData& motion, const MmsCameraCurveReplaceV1& edit) {
            ++authorEdits;
            CHECK(motion.withAuthors && edit.edits.count == 1);
            return MMS_E_CONFLICT;
        }, [&](const CameraMotionData& motion, const MmsPositiveCameraCurvesV1& edit) {
            ++positiveEdits;
            CHECK(motion.withAuthors && edit.flags == MMS_CAMERA_CURVE_REMOVE);
            return MMS_E_CONFLICT;
        });
    EvaluationStore::Client client, foreign;
    const auto prefix = Bind(store, client);
    Bind(store, foreign);
    const auto api = store.Api(client), other = store.Api(foreign);
    const auto& h = api.h;
    CHECK(h.minor == 0 && h.size == sizeof(api));
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    const auto capture = [&] {
        MmsHandle source = 0;
        CHECK(api.createCameraMotionSource(prefix.context, &query, &source) == MMS_OK);
        return source;
    };
    const auto source = capture();
    MmsCameraMotionSampleV1 result{};
    const auto sample = [&](MmsTime t) { return api.sampleCameraMotion(prefix.context, source, t, &result); };
    // Old adjacent negative keys still interpolate. Negative -> zero does
    // likewise, even though the native zero registration owns controls.
    CHECK(sample({-3,60}) == MMS_OK && result.position[0] == 5 && result.orthographic == 0);
    CHECK(sample({-1,60}) == MMS_OK && result.position[0] == 15 && result.orthographic == 1);
    CHECK(sample({INT64_MIN, UINT64_MAX}) == MMS_OK && result.position[0] == 0);
    CHECK(sample({0,1}) == MMS_OK && result.position[0] == 20 && result.orthographic == 0);
    constexpr uint64_t denominator = 18000000000000000001ULL;
    CHECK(sample({600000000000000000LL, denominator}) == MMS_OK &&
        result.position[0] == 20 && result.parentKind == MMS_CAMERA_MOTION_PARENT_NONE);
    CHECK(sample({1,30}) == MMS_OK && result.position[0] == 30 && result.orthographic == 1 &&
        result.parentKind == MMS_CAMERA_MOTION_PARENT_BONE && result.parentBone.lo == 51);
    CHECK(sample({frames::maximum,30}) == MMS_OK && result.position[0] == 30);
    CHECK(sample({frames::minimum,30}) == MMS_OK && result.position[0] == 0);
    const auto before = result;
    CHECK(sample({int64_t(frames::maximum) * 10 + 1,300}) == MMS_E_ARGUMENT);
    CHECK(sample({int64_t(frames::minimum) * 10 - 1,300}) == MMS_E_ARGUMENT);
    CHECK(sample({0,0}) == MMS_E_ARGUMENT);
    CHECK(other.sampleCameraMotion(&foreign, source, {0,1}, &result) == MMS_E_NOT_FOUND);
    const auto model = Create(prefix);
    CHECK(api.sampleCameraMotion(prefix.context, model, {0,1}, &result) == MMS_E_UNSUPPORTED);
    useOverride = true;
    const auto authored = capture();
    CHECK(api.sampleCameraMotion(prefix.context, authored, {0,1}, &result) == MMS_E_UNSUPPORTED);
    CHECK(std::memcmp(&before, &result, sizeof(result)) == 0);
    const auto extended = store.Api(client);
    CHECK(extended.h.minor == 0);
    auto invalidQuery = query;
    invalidQuery.flags = kCaptureCameraSampling; // The internal flag is never public.
    MmsHandle curves = 9182;
    CHECK(extended.createCameraSamplingSource(prefix.context, &invalidQuery, &curves) == MMS_E_ARGUMENT && curves == 9182);
    CHECK(extended.createCameraSamplingSource(prefix.context, &query, &curves) == MMS_OK && curves != 9182);
    CHECK(api.sampleCameraMotion(prefix.context, curves, {-1,20}, &result) == MMS_OK &&
        result.h.size == sizeof(result) && result.position[0] == 135 && result.fovDegrees == 45);
    CHECK(api.sampleCameraMotion(prefix.context, curves, {-5,120}, &result) == MMS_E_FAILED &&
        result.position[0] == 135);
    CHECK(api.sampleCameraMotion(prefix.context, curves, {-1,30}, &result) == MMS_OK &&
        result.position[0] == 10 && result.orthographic == 1);
    CHECK(api.sampleCameraMotion(prefix.context, curves, {-1,60}, &result) == MMS_OK &&
        result.position[0] == 15 && result.orthographic == 1);
    CHECK(store.SupportsCameraCurveWrite());
    const auto editApi = store.Api(client), foreignEdit = store.Api(foreign);
    MmsCameraCurveEditV1 row{};
    const MmsCameraCurveReplaceV1 edit{Header<MmsCameraCurveReplaceV1>(), {&row, 1, sizeof(row), 1}};
    CHECK(editApi.replaceNegativeCameraMotionCurves(prefix.context, authored, &edit) == MMS_E_UNSUPPORTED);
    CHECK(foreignEdit.replaceNegativeCameraMotionCurves(&foreign, curves, &edit) == MMS_E_NOT_FOUND);
    auto invalid = edit;
    ++invalid.edits.stride;
    CHECK(editApi.replaceNegativeCameraMotionCurves(prefix.context, curves, &invalid) == MMS_E_ARGUMENT);
    MmsResult crossThread = MMS_OK;
    std::thread worker([&] { crossThread = editApi.replaceNegativeCameraMotionCurves(prefix.context, curves, &edit); });
    worker.join();
    CHECK(crossThread == MMS_E_THREAD && authorEdits == 0);
    CHECK(editApi.replaceNegativeCameraMotionCurves(prefix.context, curves, &edit) == MMS_E_CONFLICT && authorEdits == 1);
    CHECK(api.sampleCameraMotion(prefix.context, curves, {-1,20}, &result) == MMS_OK && result.position[0] == 135);
    CHECK(store.SupportsPositiveCameraCurveWrite());
    const auto positive = store.Api(client), positiveForeign = store.Api(foreign);
    MmsPositiveCameraCurvesV1 reset{Header<MmsPositiveCameraCurvesV1>(),MMS_CAMERA_CURVE_REMOVE,0,
        {nullptr,0,sizeof(MmsCameraCurveLaneV1),1},{nullptr,0,sizeof(MmsCameraCurveParentPointV1),1}};
    CHECK(positive.replacePositiveCameraMotionCurves(prefix.context, authored, &reset) == MMS_E_UNSUPPORTED);
    CHECK(positiveForeign.replacePositiveCameraMotionCurves(&foreign, curves, &reset) == MMS_E_NOT_FOUND);
    reset.reserved = 1;
    CHECK(positive.replacePositiveCameraMotionCurves(prefix.context, curves, &reset) == MMS_E_ARGUMENT);
    reset.reserved = 0;
    CHECK(positive.replacePositiveCameraMotionCurves(prefix.context, curves, &reset) == MMS_E_CONFLICT && positiveEdits == 1);
    CHECK(prefix.release(prefix.context, curves) == MMS_OK);
    CHECK(prefix.release(prefix.context, authored) == MMS_OK);
    CHECK(prefix.release(prefix.context, model) == MMS_OK);
    CHECK(prefix.release(prefix.context, source) == MMS_OK);
}

static void CameraTransformAdmission() {
    struct SceneFixture {
        uint64_t hostRevision = 59, sceneGeneration = 42, sceneRevision = 17;
        MmsObjectRef model = object;
        MmsId bone = secondBone;
        std::array<float, 16> scaled{0, 2, 0, 0, -3, 0, 0, 0, 0, 0, 4, 0, 19, 23, 29, 1};
        uint32_t reserved = 0;
    };
    constexpr SceneFixture original{};
    auto nextScene = original;
    EvaluationStore store([&](const auto& query, uint32_t channel, uint64_t, auto& out) {
        if (channel != kEvaluationCameraMotion) { out = Data(query); return MMS_OK; }
        auto motion = std::make_shared<CameraMotionData>();
        motion->info.sceneGeneration = original.sceneGeneration;
        motion->info.sceneRevision = original.sceneRevision;
        for (const int frame : {-4, -2, 0, 5, 8}) {
            MmsCameraMotionKeyV1 key{};
            key.frame = frame;
            key.position[0] = 2; key.position[1] = -3; key.position[2] = -4;
            for (double& angle : key.rotation) angle = 1.5707963267948966;
            key.distance = -31;
            key.fovDegrees = 37;
            key.orthographic = 1;
            if (frame == -2 || frame == 5) {
                key.parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
                key.parentModel = object;
                key.parentBone = secondBone;
            } else if (frame == 8) {
                key.parentKind = MMS_CAMERA_MOTION_PARENT_UNRESOLVED;
            }
            motion->keys.push_back(key);
        }
        motion->info.keyCount = static_cast<uint32_t>(motion->keys.size());
        auto data = std::make_shared<EvaluationData>();
        data->channels = channel;
        data->hostRevision = original.hostRevision;
        data->cameraMotion = std::move(motion);
        out = std::move(data);
        return MMS_OK;
    }, kEvaluationCameraMotion | MMS_EVALUATION_CAP_BONE_CHANNELS,
        [&](const auto&, uint64_t, auto& out) {
            const auto fixture = nextScene;
            auto models = std::make_shared<EvaluationSceneModels>();
            models->push_back({fixture.model, {firstBone, fixture.bone}});
            auto source = std::make_shared<EvaluationSceneSourceData>();
            source->models = models;
            source->hostRevision = fixture.hostRevision;
            source->sceneGeneration = fixture.sceneGeneration;
            source->sceneRevision = fixture.sceneRevision;
            source->retainedBytes = 4096;
            source->evaluate = [models, fixture](const auto&, uint64_t, uint64_t, auto& result) {
                auto frame = std::make_shared<EvaluationSceneFrameData>();
                frame->models = models;
                frame->visibility = {1};
                frame->retainedBytes = 4096;
                frame->sample = [fixture](uint32_t model, uint32_t bone, MmsEvaluationScenePoseV1& pose) {
                    CHECK(model == 0 && bone == 1);
                    pose = {};
                    for (unsigned i = 0; i < 16; ++i) {
                        pose.rigid[i] = i % 5 == 0 ? 1.f : 0.f;
                        pose.scaled[i] = fixture.scaled[i];
                    }
                    pose.jointPosition[0] = 5;
                    pose.jointPosition[1] = 7;
                    pose.jointPosition[2] = 11;
                    pose.reserved = fixture.reserved;
                    return MMS_OK;
                };
                result = std::move(frame);
                return MMS_OK;
            };
            out = std::move(source);
            return MMS_OK;
        });
    EvaluationStore::Client client, other;
    const auto prefix = Bind(store, client);
    Bind(store, other);
    const auto cameraApi = store.Api(client);
    const auto sceneApi = store.Api(client), otherSceneApi = store.Api(other);
    const auto api = store.Api(client), otherApi = store.Api(other);
    const auto& header = api.h;
    CHECK(header.size == sizeof(api) && header.major == 1 && header.minor == 0);
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    MmsHandle camera = sentinel;
    CHECK(cameraApi.createCameraMotionSource(prefix.context, &query, &camera) == MMS_OK && camera != sentinel);
    const auto frameAt = [&](const MmsEvaluationApiV1& scene, MmsTime time) {
        MmsHandle source = sentinel, frame = sentinel;
        CHECK(scene.createSceneSource(scene.context, &query, &source) == MMS_OK && source != sentinel);
        const MmsEvaluationFrameQueryV1 eval{Header<MmsEvaluationFrameQueryV1>(), source, time, 0, 0, 0, 0};
        CHECK(scene.evaluateFrame(scene.context, &eval, &frame) == MMS_OK && frame != sentinel);
        CHECK(scene.release(scene.context, source) == MMS_OK);
        return frame;
    };
    const MmsTime boundTime{1, 6};
    const auto bound = frameAt(sceneApi, {5, 30});
    const auto unbound = frameAt(sceneApi, {0, 30});
    const auto foreign = frameAt(otherSceneApi, boundTime);
    const auto matrixMatches = [](const double (&matrix)[16], const std::array<double, 16>& expected) {
        for (unsigned i = 0; i < 16; ++i)
            CHECK(std::abs(matrix[i] - expected[i]) < 1e-5);
    };
    MmsCameraTransformV1 transform{};
    MmsResult workerStatus = MMS_E_FAILED;
    std::thread worker([&] {
        workerStatus = api.sampleCameraTransform(prefix.context, camera, bound, boundTime, &transform);
    });
    worker.join();
    CHECK(workerStatus == MMS_OK && HeaderOk(transform) && HeaderOk(transform.local));
    CHECK(transform.local.parentKind == MMS_CAMERA_MOTION_PARENT_BONE &&
        Same(transform.local.parentModel, object) && Same(transform.local.parentBone, secondBone));
    CHECK(transform.local.orthographic == 1 && transform.local.fovDegrees == 37 && transform.local.distance == -31);
    // Three quarter-turns in Y-X-Z order, multiplied after the transpose of
    // the scaled bone basis. The skinning translation is not the joint pivot.
    matrixMatches(transform.worldToView, {0, 0, -3, 0, -2, 0, 0, 0, 0, 4, 0, 0, 12, -41, 19, 1});
    matrixMatches(transform.viewToWorld, {0, -.5, 0, 0, 0, 0, .25, 0, -1. / 3., 0, 0, 0, 19. / 3., 6, 10.25, 1});
    for (const MmsHandle frame : {MmsHandle(0), unbound}) {
        CHECK(api.sampleCameraTransform(prefix.context, camera, frame, {0, 1}, &transform) == MMS_OK);
        CHECK(transform.local.parentKind == MMS_CAMERA_MOTION_PARENT_NONE);
        matrixMatches(transform.worldToView, {-1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 2, 4, 34, 1});
        matrixMatches(transform.viewToWorld, {-1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 2, -34, -4, 1});
    }
    CHECK(api.sampleCameraTransform(prefix.context, camera, 0, {-3, 30}, &transform) == MMS_OK &&
        transform.local.parentKind == MMS_CAMERA_MOTION_PARENT_NONE);

    const auto reject = [&](MmsHandle cameraSource, MmsHandle frame, MmsTime time, MmsResult expected) {
        auto output = Poison<MmsCameraTransformV1>();
        CHECK(api.sampleCameraTransform(prefix.context, cameraSource, frame, time, &output) == expected &&
            Unchanged(output));
    };
    reject(camera, 0, boundTime, MMS_E_NOT_READY);
    reject(camera, 0, {-2, 30}, MMS_E_UNSUPPORTED);
    reject(camera, 0, {8, 30}, MMS_E_NOT_FOUND);
    reject(camera, bound, {1, 0}, MMS_E_ARGUMENT);
    reject(camera, unbound, boundTime, MMS_E_ARGUMENT);
    reject(camera, foreign, boundTime, MMS_E_NOT_FOUND);
    reject(camera, camera, boundTime, MMS_E_UNSUPPORTED);
    reject(bound, bound, boundTime, MMS_E_UNSUPPORTED);
    reject(sentinel, bound, boundTime, MMS_E_NOT_FOUND);
    auto foreignResult = Poison<MmsCameraTransformV1>();
    CHECK(otherApi.sampleCameraTransform(&other, camera, foreign, boundTime, &foreignResult) == MMS_E_NOT_FOUND &&
        Unchanged(foreignResult));
    CHECK(api.sampleCameraTransform(prefix.context, camera, bound, boundTime, nullptr) == MMS_E_ARGUMENT);

    const auto rejectScene = [&](const SceneFixture& fixture, MmsResult expected) {
        nextScene = fixture;
        const auto frame = frameAt(sceneApi, boundTime);
        reject(camera, frame, boundTime, expected);
        CHECK(prefix.release(prefix.context, frame) == MMS_OK);
    };
    auto altered = original;
    ++altered.sceneGeneration; rejectScene(altered, MMS_E_STALE);
    altered = original;
    ++altered.sceneRevision; rejectScene(altered, MMS_E_STALE);
    altered = original;
    ++altered.hostRevision; rejectScene(altered, MMS_E_STALE);
    altered = original;
    ++altered.model.generation; rejectScene(altered, MMS_E_NOT_FOUND);
    altered = original;
    altered.bone = {999, 77}; rejectScene(altered, MMS_E_NOT_FOUND);
    altered = original;
    altered.reserved = 1; rejectScene(altered, MMS_E_FAILED);
    altered = original;
    altered.scaled[1] = std::numeric_limits<float>::quiet_NaN(); rejectScene(altered, MMS_E_FAILED);
    altered = original;
    altered.scaled[1] = 0; rejectScene(altered, MMS_E_UNSUPPORTED);

    CHECK(prefix.release(prefix.context, bound) == MMS_OK);
    reject(camera, bound, boundTime, MMS_E_NOT_FOUND);
    CHECK(prefix.release(prefix.context, unbound) == MMS_OK);
    CHECK(prefix.release(prefix.context, camera) == MMS_OK);
    CHECK(otherSceneApi.release(otherSceneApi.context, foreign) == MMS_OK);
    CHECK(!store.HasLeases(client) && !store.HasLeases(other));
}

static void SignedSceneAdmission() {
    constexpr uint64_t sceneGeneration = 12, sceneRevision = 34, hostRevision = 56;
    constexpr uint64_t fixtureBytes = 4096;
    unsigned signedCaptures = 0;
    uint64_t captureLimit = 0;
    float liveValue = 14;
    const auto capture = [&](std::shared_ptr<const EvaluationSceneSourceData>& out) {
        auto models = std::make_shared<EvaluationSceneModels>();
        models->push_back({object, {firstBone}});
        auto source = std::make_shared<EvaluationSceneSourceData>();
        source->models = models;
        source->hostRevision = hostRevision;
        source->sceneGeneration = sceneGeneration;
        source->sceneRevision = sceneRevision;
        source->retainedBytes = fixtureBytes;
        source->evaluate = [models, frozenValue = liveValue](const auto& time, uint64_t, uint64_t, auto& result) {
            auto frame = std::make_shared<EvaluationSceneFrameData>();
            frame->models = models;
            frame->visibility = {static_cast<uint8_t>(time.SignedDiscreteFrame() < -1)};
            frame->retainedBytes = fixtureBytes;
            frame->sample = [time, frozenValue](uint32_t, uint32_t, MmsEvaluationScenePoseV1& pose) {
                pose = {};
                for (unsigned axis = 0; axis < 16; axis += 5) pose.scaled[axis] = 1;
                pose.jointPosition[0] = static_cast<float>(time.SignedDiscreteFrame());
                // A float frame alone could not distinguish these sides.
                pose.jointPosition[1] = time.Frame() < -1 ? 1.0f : 0.0f;
                pose.jointPosition[2] = frozenValue;
                return MMS_OK;
            };
            result = std::move(frame);
            return MMS_OK;
        };
        out = std::move(source);
        return MMS_OK;
    };
    EvaluationStore store([&](const auto&, uint32_t channel, uint64_t, auto& out) {
        auto motion = std::make_shared<CameraMotionData>();
        motion->info.sceneGeneration = sceneGeneration;
        motion->info.sceneRevision = sceneRevision;
        for (const int frame : {-10, 0}) {
            MmsCameraMotionKeyV1 key{};
            key.frame = frame; key.fovDegrees = 45; key.distance = -20;
            key.parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
            key.parentModel = object; key.parentBone = firstBone;
            motion->keys.push_back(key);
        }
        motion->info.keyCount = static_cast<uint32_t>(motion->keys.size());
        auto data = std::make_shared<EvaluationData>();
        data->channels = channel; data->hostRevision = hostRevision;
        data->cameraMotion = std::move(motion);
        out = std::move(data);
        return MMS_OK;
    }, kEvaluationCameraMotion, [&](const auto&, uint64_t, auto& out) { return capture(out); },
        {}, {}, {}, {}, {}, {}, {}, {}, [&](uint32_t kind, uint64_t budget, auto& out) {
            ++signedCaptures;
            captureLimit = budget;
            if (kind != MMS_EVALUATION_SIGNED_SCENE_SKELETON) return MMS_E_UNSUPPORTED;
            return capture(out);
        });
    EvaluationStore::Client client, other;
    Bind(store, client); Bind(store, other);
    const auto scene = store.Api(client);
    const auto api = store.Api(client), foreign = store.Api(other);
    const auto cameraApi = store.Api(client);
    const auto context = scene.context;
    const auto& header = api.h;
    CHECK(header.size == sizeof(api) && header.major == 1 && header.minor == 0);
    MmsEvaluationSignedSceneQueryV1 query{Header<MmsEvaluationSignedSceneQueryV1>(), 0,
        MMS_EVALUATION_SIGNED_SCENE_SKELETON, 0};
    MmsHandle signedSource = sentinel, legacySource = sentinel, camera = sentinel;
    const MmsEvaluationSceneQueryV1 legacyQuery{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    CHECK(scene.createSceneSource(context, &legacyQuery, &legacySource) == MMS_OK);
    CHECK(cameraApi.createCameraMotionSource(context, &legacyQuery, &camera) == MMS_OK);
    auto badCapture = query;
    badCapture.kind = MMS_EVALUATION_SIGNED_SCENE_REFERENCES + 1;
    CHECK(api.createSignedSceneSource(context, &badCapture, &signedSource) == MMS_E_ARGUMENT && signedSource == sentinel);
    badCapture = query;
    badCapture.reserved = 1;
    CHECK(api.createSignedSceneSource(context, &badCapture, &signedSource) == MMS_E_ARGUMENT && signedSource == sentinel);
    badCapture = query;
    badCapture.maxRetainedBytes = 64 * MiB + 1;
    CHECK(api.createSignedSceneSource(context, &badCapture, &signedSource) == MMS_E_ARGUMENT && signedSource == sentinel);
    MmsResult workerStatus = MMS_OK;
    std::thread workerCapture([&] { workerStatus = api.createSignedSceneSource(context, &query, &signedSource); });
    workerCapture.join();
    CHECK(workerStatus == MMS_E_THREAD && signedSource == sentinel && signedCaptures == 0);
    badCapture.maxRetainedBytes = fixtureBytes;
    CHECK(api.createSignedSceneSource(context, &badCapture, &signedSource) == MMS_E_MEMORY && signedSource == sentinel);
    CHECK(signedCaptures == 1 && captureLimit == fixtureBytes && client.active == 0);
    CHECK(api.createSignedSceneSource(context, &query, &signedSource) == MMS_OK && signedSource != sentinel);
    CHECK(signedCaptures == 2 && captureLimit == 64 * MiB);
    liveValue = 99;
    MmsEvaluationFrameQueryV1 request{Header<MmsEvaluationFrameQueryV1>(), signedSource, {-2, 60}, 0, 0, 0, 0};
    MmsHandle rejected = sentinel;
    CHECK(scene.evaluateFrame(context, &request, &rejected) == MMS_E_ARGUMENT && rejected == sentinel);
    CHECK(foreign.evaluateSignedFrame(&other, &request, &rejected) == MMS_E_NOT_FOUND && rejected == sentinel);
    auto invalid = request;
    invalid.source = legacySource;
    CHECK(api.evaluateSignedFrame(context, &invalid, &rejected) == MMS_E_UNSUPPORTED && rejected == sentinel);
    invalid.time = {0, 1};
    CHECK(api.evaluateSignedFrame(context, &invalid, &rejected) == MMS_E_UNSUPPORTED && rejected == sentinel);
    invalid = request;
    invalid.time.denominator = 0;
    CHECK(api.evaluateSignedFrame(context, &invalid, &rejected) == MMS_E_ARGUMENT && rejected == sentinel);
    invalid.time = {int64_t(mikumikustudio::frame_limits::minimum) * 10 - 1, 300};
    CHECK(api.evaluateSignedFrame(context, &invalid, &rejected) == MMS_E_ARGUMENT && rejected == sentinel);
    invalid = request;
    invalid.maxWorkspaceBytes = fixtureBytes;
    CHECK(api.evaluateSignedFrame(context, &invalid, &rejected) == MMS_E_MEMORY && rejected == sentinel);
    CHECK(client.active == 0 && client.workspaceBytes == 0);

    MmsHandle exact = sentinel;
    std::thread evaluate([&] { workerStatus = api.evaluateSignedFrame(context, &request, &exact); });
    evaluate.join();
    CHECK(workerStatus == MMS_OK && exact != sentinel);
    auto info = Poison<MmsEvaluationFrameInfoV1>();
    CHECK(scene.describeFrame(context, exact, &info) == MMS_OK && HeaderOk(info));
    CHECK(info.time.numerator == -1 && info.time.denominator == 30 && info.hostRevision == hostRevision);
    MmsCameraTransformV1 view{};
    CHECK(api.sampleCameraTransform(context, camera, exact, {-1, 30}, &view) == MMS_OK);
    CHECK(view.local.parentKind == MMS_CAMERA_MOTION_PARENT_BONE && view.worldToView[12] == 1 &&
        view.viewToWorld[12] == -1 && view.viewToWorld[14] == 14);

    // This near-boundary time rounds to frame -1 before the signed exact-side correction.
    request.time = {-10000000000000001ll, 300000000000000000ull};
    MmsHandle before = sentinel;
    CHECK(api.evaluateSignedFrame(context, &request, &before) == MMS_OK && before != sentinel);
    request.time = {0, 1};
    MmsHandle zero = sentinel;
    CHECK(scene.evaluateFrame(context, &request, &zero) == MMS_OK && zero != sentinel);
    CHECK(scene.release(context, signedSource) == MMS_OK);
    auto model = Poison<MmsEvaluationSceneModelV1>();
    auto pose = Poison<MmsEvaluationScenePoseV1>();
    CHECK(scene.frameModelAt(context, before, 0, &model) == MMS_OK && model.visibility == 1);
    CHECK(scene.readBonePose(context, before, 0, 0, &pose) == MMS_OK && HeaderOk(pose) &&
        Same(pose.bone, firstBone) && pose.jointPosition[0] == -2 && pose.jointPosition[1] == 1 &&
        pose.jointPosition[2] == 14);
    CHECK(scene.frameModelAt(context, exact, 0, &model) == MMS_OK && model.visibility == 0);
    CHECK(scene.readBonePose(context, zero, 0, 0, &pose) == MMS_OK && pose.jointPosition[0] == 0 &&
        pose.jointPosition[2] == 14);
    for (const MmsHandle handle : {legacySource, camera, exact, before, zero})
        CHECK(scene.release(context, handle) == MMS_OK);
    CHECK(!store.HasLeases(client) && !store.HasLeases(other));
}

static void EnvironmentMotionAdmission() {
    enum class CaptureFault { None, Unsorted, NoZero, KeyFlags, KeyHeader, KeyValue, TrackMask, NoSampler };
    CaptureFault fault = CaptureFault::None;
    unsigned captures = 0;
    uint64_t captureBudget = 0;
    constexpr uint64_t hostBytes = 1024;
    EvaluationStore store([&](const auto& query, uint32_t channel, uint64_t limit, auto& out) {
        if (channel != kEvaluationEnvironmentMotion) { out = Data(query); return MMS_OK; }
        ++captures;
        captureBudget = limit;
        auto motion = std::make_shared<EnvironmentMotionData>();
        motion->info.sceneGeneration = 41;
        motion->info.sceneRevision = 17;
        motion->info.authoredTracks = 1u << MMS_ENVIRONMENT_LIGHT;
        for (uint32_t track = 0; track < motion->keys.size(); ++track) {
            for (const int frame : {-5, 0}) {
                MmsEnvironmentMotionKeyV1 key{};
                key.h = Header<MmsEnvironmentMotionKeyV1>();
                key.frame = frame;
                if (track == MMS_ENVIRONMENT_LIGHT) {
                    key.value.light = {{1, 2, 3}, {.1f, .2f, .3f}};
                    if (frame < 0) key.flags = MMS_MOTION_KEY_SELECTED | MMS_ENVIRONMENT_KEY_AUTHORED;
                } else if (track == MMS_ENVIRONMENT_SHADOW) {
                    key.value.shadow = {.5f, 2};
                } else {
                    key.value.gravity = {{0, -1, 0}, 9.8f, 11, 1};
                }
                motion->keys[track].push_back(key);
            }
        }
        if (fault != CaptureFault::NoSampler) {
            motion->sample = [](const auto& keys, const auto& time, uint32_t flags, auto& out) {
                out.light = keys[MMS_ENVIRONMENT_LIGHT].front().value.light;
                out.light.direction[0] = float(time.Frame());
                out.shadow = {flags ? .75f : .25f, 2};
                out.gravity = keys[MMS_ENVIRONMENT_GRAVITY].front().value.gravity;
                out.gravity.noise = time.SignedDiscreteFrame();
                if (time.Frame() == 1.) {
                    out.gravity.acceleration = std::numeric_limits<float>::infinity();
                } else if (time.Frame() == 2.) {
                    return MMS_E_CANCELLED;
                }
                return MMS_OK;
            };
        }
        auto& light = motion->keys[MMS_ENVIRONMENT_LIGHT];
        switch (fault) {
        case CaptureFault::Unsorted: std::swap(light[0], light[1]); break;
        case CaptureFault::NoZero: light.pop_back(); break;
        case CaptureFault::KeyFlags: light[0].flags |= 0x80000000u; break;
        case CaptureFault::KeyHeader: light[0].h.size = 0; break;
        case CaptureFault::KeyValue: motion->keys[MMS_ENVIRONMENT_SHADOW][0].value.shadow.mode = 3; break;
        case CaptureFault::TrackMask: motion->info.authoredTracks |= 8u; break;
        default: break;
        }
        auto data = std::make_shared<EvaluationData>();
        data->channels = channel;
        data->retainedBytes = hostBytes;
        data->environmentMotion = std::move(motion);
        out = std::move(data);
        return MMS_OK;
    }, MMS_EVALUATION_CAP_BONE_CHANNELS | kEvaluationEnvironmentMotion);
    EvaluationStore::Client client, other;
    const auto prefix = Bind(store, client);
    Bind(store, other);
    const auto api = store.Api(client), foreign = store.Api(other);
    const auto& header = api.h;
    CHECK(header.size == sizeof(api) && header.major == 1 && header.minor == 0);
    const auto context = prefix.context;
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    auto invalid = query;
    invalid.flags = 1;
    MmsHandle rejected = sentinel;
    CHECK(api.createEnvironmentMotionSource(context, &invalid, &rejected) == MMS_E_ARGUMENT && rejected == sentinel);
    invalid = query;
    invalid.reserved = 1;
    CHECK(api.createEnvironmentMotionSource(context, &invalid, &rejected) == MMS_E_ARGUMENT && rejected == sentinel);
    invalid = query;
    invalid.maxRetainedBytes = 64 * MiB + 1;
    CHECK(api.createEnvironmentMotionSource(context, &invalid, &rejected) == MMS_E_ARGUMENT && rejected == sentinel);
    MmsResult workerStatus = MMS_E_FAILED;
    std::thread workerCapture([&] { workerStatus = api.createEnvironmentMotionSource(context, &query, &rejected); });
    workerCapture.join();
    CHECK(workerStatus == MMS_E_THREAD && rejected == sentinel && captures == 0);
    for (const auto malformed : {CaptureFault::Unsorted, CaptureFault::NoZero, CaptureFault::KeyFlags,
            CaptureFault::KeyHeader, CaptureFault::KeyValue, CaptureFault::TrackMask, CaptureFault::NoSampler}) {
        fault = malformed;
        CHECK(api.createEnvironmentMotionSource(context, &query, &rejected) == MMS_E_FAILED && rejected == sentinel);
        CHECK(!store.HasLeases(client));
    }
    fault = CaptureFault::None;
    invalid.maxRetainedBytes = hostBytes;
    CHECK(api.createEnvironmentMotionSource(context, &invalid, &rejected) == MMS_E_MEMORY && rejected == sentinel);
    CHECK(captureBudget == hostBytes && !store.HasLeases(client));

    MmsHandle source = sentinel;
    CHECK(api.createEnvironmentMotionSource(context, &query, &source) == MMS_OK && source != sentinel);
    CHECK(captureBudget == 64 * MiB);
    auto info = Poison<MmsEnvironmentMotionInfoV1>();
    CHECK(foreign.describeEnvironmentMotion(&other, source, &info) == MMS_E_NOT_FOUND && Unchanged(info));
    CHECK(api.describeEnvironmentMotion(context, source, &info) == MMS_OK && HeaderOk(info));
    CHECK(info.captureId && info.sceneGeneration == 41 && info.sceneRevision == 17 && info.retainedBytes > hostBytes);
    CHECK(info.keyCounts[0] == 2 && info.keyCounts[1] == 2 && info.keyCounts[2] == 2 && info.authoredTracks == 1u);
    auto rows = Poison<std::array<MmsEnvironmentMotionKeyV1, 2>>();
    CHECK(foreign.readEnvironmentMotionKeys(&other, source, MMS_ENVIRONMENT_LIGHT, 0, 2, rows.data()) == MMS_E_NOT_FOUND &&
        Unchanged(rows));
    CHECK(api.readEnvironmentMotionKeys(context, source, 3, 0, 2, rows.data()) == MMS_E_ARGUMENT && Unchanged(rows));
    CHECK(api.readEnvironmentMotionKeys(context, source, MMS_ENVIRONMENT_SHADOW, 1, 2, rows.data()) == MMS_E_ARGUMENT &&
        Unchanged(rows));
    CHECK(api.readEnvironmentMotionKeys(context, source, MMS_ENVIRONMENT_GRAVITY, 2, 0, nullptr) == MMS_OK);
    CHECK(api.readEnvironmentMotionKeys(context, source, MMS_ENVIRONMENT_LIGHT, 0, 2, rows.data()) == MMS_OK &&
        HeaderOk(rows[0]) && HeaderOk(rows[1]));
    CHECK(rows[0].frame == -5 && rows[0].flags == (MMS_MOTION_KEY_SELECTED | MMS_ENVIRONMENT_KEY_AUTHORED) &&
        rows[0].value.light.color[2] == .3f && rows[1].frame == 0 && !rows[1].flags);

    const auto unrelated = Create(prefix);
    auto sample = Poison<MmsEnvironmentMotionSampleV1>();
    CHECK(api.sampleEnvironmentMotion(context, unrelated, {0, 1}, 0, &sample) == MMS_E_UNSUPPORTED && Unchanged(sample));
    CHECK(foreign.sampleEnvironmentMotion(&other, source, {0, 1}, 0, &sample) == MMS_E_NOT_FOUND && Unchanged(sample));
    const MmsEvaluationFrameQueryV1 frame{Header<MmsEvaluationFrameQueryV1>(), source, {-5, 30}, 0, 0, 0, 0};
    CHECK(api.evaluateSignedFrame(context, &frame, &rejected) == MMS_E_UNSUPPORTED && rejected == sentinel);
    CHECK(api.sampleEnvironmentMotion(context, source, {1, 0}, 0, &sample) == MMS_E_ARGUMENT && Unchanged(sample));
    CHECK(api.sampleEnvironmentMotion(context, source, {0, 1}, 2, &sample) == MMS_E_ARGUMENT && Unchanged(sample));
    CHECK(api.sampleEnvironmentMotion(context, source, {1, 30}, 0, &sample) == MMS_E_FAILED && Unchanged(sample));
    CHECK(api.sampleEnvironmentMotion(context, source, {2, 30}, 0, &sample) == MMS_E_CANCELLED && Unchanged(sample));
    MmsHandle retained = sentinel;
    CHECK(prefix.retain(context, source, &retained) == MMS_OK && retained != sentinel);
    CHECK(prefix.release(context, source) == MMS_OK);
    std::thread worker([&] {
        workerStatus = api.sampleEnvironmentMotion(context, retained, {-11, 60},
            MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW, &sample);
    });
    worker.join();
    CHECK(workerStatus == MMS_OK && HeaderOk(sample) && sample.light.direction[0] == -5.5f &&
        sample.shadow.distance == .75f && sample.gravity.noise == -6);
    CHECK(api.sampleEnvironmentMotion(context, retained, {-50000000000000001ll, 300000000000000000ull},
        0, &sample) == MMS_OK && sample.light.direction[0] == -5.f && sample.shadow.distance == .25f &&
        sample.gravity.noise == -6);
    CHECK(api.sampleEnvironmentMotion(context, retained, {-5, 30}, 0, &sample) == MMS_OK && sample.gravity.noise == -5);
    store.Retire(client);
    sample = Poison<MmsEnvironmentMotionSampleV1>();
    CHECK(api.sampleEnvironmentMotion(context, retained, {0, 1}, 0, &sample) == MMS_E_NOT_READY && Unchanged(sample));
    CHECK(prefix.release(context, retained) == MMS_OK && prefix.release(context, unrelated) == MMS_OK);
    CHECK(!store.HasLeases(client) && !store.HasLeases(other));
}

int main() {
    BasicAndIsolation(); InvalidInputs(); UnsupportedBones(); InvalidCapturedData(); Quotas();
    AdmittedReadAndRetirement(); CaptureReentryAndRetirement(); ParallelReadsAndQueries();
    NoAllocationReadsAndRetainedRetirement(); ExactRationalTime(); ConcurrentLastReferenceSettlement();
    ExceptionsAndAllocationAtomicity(); CameraMotionWriteAdmission(); CameraMotionSampleAdmission();
    CameraTransformAdmission();
    PositiveBoneCurveAdmission(); SignedBoneValueAdmission(); SignedSceneAdmission(); EnvironmentMotionAdmission();
    std::printf("PASS %u evaluation store checks\n", checks); return 0;
}
