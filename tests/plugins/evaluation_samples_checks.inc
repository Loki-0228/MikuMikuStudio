namespace evaluation_samples_checks {
static MmsSampleTimeV1 At(uint64_t id, int64_t numerator, uint64_t denominator) {
    return {Header<MmsSampleTimeV1>(), id, {numerator, denominator}};
}

template<size_t N>
static MmsSampleRequestV1 Batch(const Api& api, MmsHandle source, const MmsSampleTimeV1 (&times)[N]) {
    return {Header<MmsSampleRequestV1>(), source, DescribeSource(api, source).hostRevision, 42,
            {times, N, sizeof(MmsSampleTimeV1), 1}, 0, 0,
            MMS_EVALUATION_SCENE_SKELETON, MMS_SAMPLE_STAGE_ANIMATION, MMS_SAMPLE_NO_PHYSICS, 0};
}

static MmsHandle Start(const Api& api, const MmsSampleRequestV1& request) {
    MmsHandle job = sentinel;
    CHECK(api.requestSamples(api.context, &request, &job) == MMS_OK && job && job != sentinel && job != request.source);
    return job;
}

template<class Predicate>
static bool Until(Predicate done) {
    const auto deadline = GetTickCount64() + 5000;
    while (!done()) {
        if (GetTickCount64() >= deadline) return false;
        Sleep(1);
    }
    return true;
}

static MmsSampleJobInfoV1 Complete(const Api& api, MmsHandle job) {
    MmsSampleJobInfoV1 info{};
    MmsResult status;
    CHECK(Until([&] {
        status = api.querySamples(api.context, job, &info);
        return status != MMS_OK || (info.state != MMS_SAMPLE_QUEUED && info.state != MMS_SAMPLE_RUNNING);
    }));
    CHECK(status == MMS_OK && HeaderOk(info) && info.state == MMS_SAMPLE_COMPLETE && info.completed == info.count);
    return info;
}

static MmsSampleResultV1 Read(const Api& api, MmsHandle job, uint32_t index, uint64_t sampleId, MmsResult expected) {
    auto row = Poison<MmsSampleResultV1>();
    CHECK(api.readSample(api.context, job, index, &row) == MMS_OK && HeaderOk(row));
    if (row.sampleId != sampleId || row.status != expected || bool(row.frame) != (expected == MMS_OK))
        std::fprintf(stderr, "sample[%u] id=%llu status=%d frame=%llu, expected id=%llu status=%d\n",
                     index, row.sampleId, row.status, row.frame, sampleId, expected);
    CHECK(row.sampleId == sampleId && row.status == expected && bool(row.frame) == (expected == MMS_OK));
    CHECK(row.physicsPolicy == MMS_SAMPLE_NO_PHYSICS);
    return row;
}

static void Drained(EvaluationStore& store, EvaluationStore::Client& client) {
    CHECK(Until([&] { return !store.HasLeases(client); }));
    CHECK(!client.handles && !client.active && !client.bytes && !client.workspaceBytes);
}

static void Admission() {
    section = "sample capability discovery and request validation before scheduling";
    EvaluationStore::Client unavailable;
    EvaluationStore channelsOnly(ChannelCapture(), 1);
    const auto absent = Bind(channelsOnly, unavailable);
    auto caps = Poison<MmsSampleCapsV1>();
    CHECK(absent.sampleCapabilities(absent.context, &caps) == MMS_E_UNSUPPORTED && Unchanged(caps));
    auto control = std::make_shared<Control>();
    EvaluationStore::Client client, foreign;
    auto store = Store(control);
    const auto api = Bind(*store, client), other = Bind(*store, foreign);
    CHECK(api.sampleCapabilities && api.requestSamples && api.querySamples && api.readSample &&
          api.cancelSamples && api.releaseSamples);
    CHECK(api.sampleCapabilities(api.context, &caps) == MMS_OK && HeaderOk(caps));
    CHECK(caps.maximumBytes == 128 * MiB && caps.maxWorkspaceBytes == 128 * MiB &&
          caps.maxSamples == 64 && caps.maxJobsPerClient == 4 && !caps.flags);
    CHECK(caps.channels == MMS_EVALUATION_SCENE_SKELETON && caps.stage == MMS_SAMPLE_STAGE_ANIMATION &&
          caps.physicsPolicies == MMS_SAMPLE_NO_PHYSICS);
    const auto source = Capture(api);
    MmsSampleTimeV1 times[]{At(1, 0, 1), At(2, 1, 3)};
    const auto request = Batch(api, source, times);
    MmsHandle out = sentinel;
    CHECK(api.requestSamples(api.context, nullptr, &out) == MMS_E_ARGUMENT && out == sentinel);
    CHECK(api.requestSamples(api.context, &request, nullptr) == MMS_E_ARGUMENT);
    CHECK(other.requestSamples(other.context, &request, &out) == MMS_E_NOT_FOUND && out == sentinel);
    const auto reject = [&](auto edit, MmsResult expected = MMS_E_ARGUMENT) {
        auto bad = request;
        MmsSampleTimeV1 copy[]{times[0], times[1]};
        bad.times.data = copy;
        edit(bad, copy);
        CHECK(api.requestSamples(api.context, &bad, &out) == expected && out == sentinel);
    };
    reject([](auto& r, auto*) { ++r.h.minor; });
    reject([](auto& r, auto*) { r.flags = 1; });
    reject([](auto& r, auto*) { r.requestId = 0; });
    reject([](auto& r, auto*) { r.stage = 0; }, MMS_E_UNSUPPORTED);
    reject([](auto& r, auto*) { r.channels |= 2; }, MMS_E_UNSUPPORTED);
    reject([](auto& r, auto*) { ++r.expectedSourceRevision; }, MMS_E_STALE);
    reject([](auto& r, auto*) { r.times.data = nullptr; });
    reject([](auto& r, auto*) { r.times.count = 0; });
    reject([](auto& r, auto*) { r.times.count = UINT64_MAX; }, MMS_E_MEMORY);
    reject([](auto& r, auto*) { ++r.times.stride; });
    reject([](auto& r, auto*) { ++r.times.recordVersion; });
    reject([](auto&, auto* t) { --t[1].h.size; });
    reject([](auto&, auto* t) { t[1].time.denominator = 0; });
    reject([](auto&, auto* t) { t[1].sampleId = 0; });
    reject([](auto&, auto* t) { t[1].sampleId = t[0].sampleId; });
    reject([&](auto& r, auto*) { r.maximumBytes = caps.maximumBytes + 1; });
    reject([&](auto& r, auto*) { r.maxWorkspaceBytes = caps.maxWorkspaceBytes + 1; });
    for (auto policy : {MMS_SAMPLE_CACHED_STATE, MMS_SAMPLE_BAKED_STATE, MMS_SAMPLE_INDEPENDENT_SIMULATION})
        reject([&](auto& r, auto*) { r.physicsPolicy = policy; }, MMS_E_UNSUPPORTED);
    failAfter = 0;
    const auto noMemory = api.requestSamples(api.context, &request, &out);
    failAfter = -1;
    CHECK(noMemory == MMS_E_MEMORY && out == sentinel);
    CHECK(!control->evaluations && client.handles == 1 && client.bytes == DescribeSource(api, source).retainedBytes);
    CHECK(api.release(api.context, source) == MMS_OK);
    Drained(*store, client);
}

static void FrozenTimeAndLeases() {
    section = "signed sample input copy, exact time keys, generation pinning and independent frame leases";
    auto control = std::make_shared<Control>();
    auto gate = control->evaluateGate = std::make_shared<Gate>();
    EvaluationStore::Client client, foreign;
    const auto capture = SceneCapture(control);
    EvaluationStore store(ChannelCapture(), 1, capture, {}, {}, {}, {}, {}, {}, {}, {},
        [&](uint32_t kind, uint64_t budget, auto& out) {
            if (kind != MMS_EVALUATION_SIGNED_SCENE_SKELETON) return MMS_E_UNSUPPORTED;
            return capture(SceneQuery(), budget, out);
        });
    const auto api = Bind(store, client), other = Bind(store, foreign);
    const MmsEvaluationSignedSceneQueryV1 signedQuery{
        Header<MmsEvaluationSignedSceneQueryV1>(), 0, MMS_EVALUATION_SIGNED_SCENE_SKELETON, 0};
    MmsHandle source{};
    CHECK(api.createSignedSceneSource(api.context, &signedQuery, &source) == MMS_OK);
    const auto snapshot = DescribeSource(api, source);
    // The last two times round to the same floating frame but straddle a discrete key.
    MmsSampleTimeV1 times[]{At(77, 2, 4), At(9, -2, 8), At(5, 1, 2), At(3, 0, UINT64_MAX),
                            At(30, INT64_MIN, uint64_t(1) << 63),
                            At(21, 9007199254740992ll, 270215977642229761ull), At(18, 1, 30)};
    auto request = Batch(api, source, times);
    const auto job = Start(api, request);
    CHECK(WaitForSingleObject(gate->ready, 5000) == WAIT_OBJECT_0);
    auto info = Poison<MmsSampleJobInfoV1>();
    auto pending = Poison<MmsSampleResultV1>();
    CHECK(other.querySamples(other.context, job, &info) == MMS_E_NOT_FOUND && Unchanged(info));
    CHECK(other.readSample(other.context, job, 0, &pending) == MMS_E_NOT_FOUND && Unchanged(pending));
    CHECK(other.cancelSamples(other.context, job) == MMS_E_NOT_FOUND);
    CHECK(other.releaseSamples(other.context, job) == MMS_E_NOT_FOUND);
    CHECK(api.readSample(api.context, job, 0, &pending) == MMS_E_NOT_READY && Unchanged(pending));
    CHECK(api.readSample(api.context, job, 7, &pending) == MMS_E_ARGUMENT && Unchanged(pending));
    CHECK(api.querySamples(api.context, job, &info) == MMS_OK && info.state == MMS_SAMPLE_RUNNING &&
          info.count == 7 && !info.completed && !info.succeeded);
    std::memset(times, 0, sizeof(times));
    request = {};
    CHECK(api.release(api.context, source) == MMS_OK);
    control->generation = 50;
    const auto replacement = Capture(api);
    CHECK(DescribeSource(api, replacement).captureId != snapshot.captureId);
    CHECK(api.release(api.context, replacement) == MMS_OK && store.HasLeases(client));
    SetEvent(gate->proceed);
    info = Complete(api, job);
    CHECK(info.count == 7 && info.succeeded == 7 && info.requestId == 42 && control->evaluations == 6);
    CHECK(info.captureId == snapshot.captureId && info.hostRevision == snapshot.hostRevision);
    const MmsSampleTimeV1 expected[]{At(77, 1, 2), At(9, -1, 4), At(5, 1, 2), At(3, 0, 1),
                                     At(30, -1, 1), At(21, 9007199254740992ll, 270215977642229761ull), At(18, 1, 30)};
    const double frames[]{15., -7.5, 15., 0., -30., 1., 1.};
    MmsHandle leases[7]{};
    uint64_t frameIds[7]{}, bytes = 0;
    for (uint32_t i = 0; i < info.count; ++i) {
        const auto item = Read(api, job, i, expected[i].sampleId, MMS_OK);
        const auto frame = DescribeFrame(api, item.frame);
        CHECK(Bits(item.time, expected[i].time) && Bits(item.time, frame.time));
        CHECK(frame.captureId == info.captureId && frame.hostRevision == info.hostRevision && frame.frameId);
        leases[i] = item.frame;
        frameIds[i] = frame.frameId;
        if (i != 2) bytes += frame.retainedBytes;
    }
    CHECK(info.retainedBytes == bytes && frameIds[0] == frameIds[2] && leases[0] != leases[2]);
    CHECK(frameIds[5] != frameIds[6]);
    const auto repeat = Read(api, job, 2, 5, MMS_OK);
    CHECK(repeat.frame != leases[2] && DescribeFrame(api, repeat.frame).frameId == frameIds[2]);
    CHECK(api.release(api.context, repeat.frame) == MMS_OK);
    CHECK(api.cancelSamples(api.context, job) == MMS_OK);
    CHECK(api.readSample(api.context, job, 0, &pending) == MMS_E_CANCELLED && Unchanged(pending));
    CHECK(api.releaseSamples(api.context, job) == MMS_OK);
    CHECK(api.releaseSamples(api.context, job) == MMS_E_NOT_FOUND);
    for (uint32_t i = 0; i < 7; ++i) {
        MmsEvaluationScenePoseV1 pose{};
        CHECK(api.readBonePose(api.context, leases[i], 0, 1, &pose) == MMS_OK && PoseMatches(pose, frames[i], 3, 0, 1));
        CHECK(api.release(api.context, leases[i]) == MMS_OK);
    }
    Drained(store, client);
}

static void PartialResults() {
    section = "per-item range and aggregate frame budget failures, exact deduplication";
    auto control = std::make_shared<Control>();
    EvaluationStore::Client client;
    auto store = Store(control);
    const auto api = Bind(*store, client);
    const auto source = Capture(api);
    const auto baseline = Evaluate(api, source);
    const auto oneFrame = DescribeFrame(api, baseline).retainedBytes;
    CHECK(api.release(api.context, baseline) == MMS_OK);
    MmsSampleTimeV1 times[]{At(7, -1, 30), At(13, INT64_MAX, 1), At(9, 1, 3), At(21, 1, 8), At(23, 3, 9)};
    auto request = Batch(api, source, times);
    request.maximumBytes = oneFrame;
    const auto job = Start(api, request);
    const auto info = Complete(api, job);
    CHECK(info.count == 5 && info.succeeded == 2 && info.retainedBytes == oneFrame);
    Read(api, job, 0, 7, MMS_E_ARGUMENT);
    Read(api, job, 1, 13, MMS_E_ARGUMENT);
    const auto first = Read(api, job, 2, 9, MMS_OK);
    Read(api, job, 3, 21, MMS_E_MEMORY);
    const auto duplicate = Read(api, job, 4, 23, MMS_OK);
    CHECK(DescribeFrame(api, first.frame).frameId == DescribeFrame(api, duplicate.frame).frameId);
    CHECK(api.releaseSamples(api.context, job) == MMS_OK);
    CHECK(api.release(api.context, first.frame) == MMS_OK && api.release(api.context, duplicate.frame) == MMS_OK);

    const MmsSampleTimeV1 single[]{At(18, 1, 30)};
    request = Batch(api, source, single);
    request.maxWorkspaceBytes = oneFrame - 1;
    const auto limited = Start(api, request);
    const auto failed = Complete(api, limited);
    CHECK(!failed.succeeded && !failed.retainedBytes);
    Read(api, limited, 0, 18, MMS_E_MEMORY);
    CHECK(api.releaseSamples(api.context, limited) == MMS_OK);

    MmsSampleTimeV1 full[64];
    for (unsigned i = 0; i < 64; ++i) full[i] = At(i + 1, i + 1, 30 * (i + 1));
    request = Batch(api, source, full);
    request.maximumBytes = oneFrame;
    const auto before = control->evaluations.load();
    const auto many = Start(api, request);
    const auto done = Complete(api, many);
    CHECK(done.count == 64 && done.succeeded == 64 && done.retainedBytes == oneFrame);
    CHECK(control->evaluations == before + 1);
    auto missing = Poison<MmsSampleResultV1>();
    failAfter = 0;
    const auto noMemory = api.readSample(api.context, many, 63, &missing);
    failAfter = -1;
    CHECK(noMemory == MMS_E_MEMORY && Unchanged(missing));
    const auto last = Read(api, many, 63, 64, MMS_OK);
    CHECK(api.release(api.context, source) == MMS_OK && api.releaseSamples(api.context, many) == MMS_OK);
    CHECK(api.release(api.context, last.frame) == MMS_OK);
    Drained(*store, client);
}

static void QueueAndCancel() {
    section = "sample queue admission, cancellation before execution and late results";
    auto control = std::make_shared<Control>();
    auto gate = control->evaluateGate = std::make_shared<Gate>();
    EvaluationStore::Client client;
    auto store = Store(control);
    const auto api = Bind(*store, client);
    const auto source = Capture(api);
    const MmsSampleTimeV1 times[]{At(1, 1, 30), At(2, 2, 30)};
    auto request = Batch(api, source, times);
    const auto running = Start(api, request);
    CHECK(WaitForSingleObject(gate->ready, 5000) == WAIT_OBJECT_0);
    MmsHandle queued[3]{};
    for (auto& job : queued) {
        ++request.requestId;
        job = Start(api, request);
    }
    MmsHandle excess = sentinel;
    ++request.requestId;
    CHECK(api.requestSamples(api.context, &request, &excess) == MMS_E_BUSY && excess == sentinel);
    MmsSampleJobInfoV1 info{};
    CHECK(api.querySamples(api.context, queued[0], &info) == MMS_OK && info.state == MMS_SAMPLE_QUEUED);
    CHECK(api.cancelSamples(api.context, queued[0]) == MMS_OK);
    CHECK(api.querySamples(api.context, queued[0], &info) == MMS_OK && info.state == MMS_SAMPLE_CANCELLED);
    for (auto job : queued) CHECK(api.releaseSamples(api.context, job) == MMS_OK);
    CHECK(api.cancelSamples(api.context, running) == MMS_OK && api.cancelSamples(api.context, running) == MMS_OK);
    CHECK(api.querySamples(api.context, running, &info) == MMS_OK && info.state == MMS_SAMPLE_CANCELLED);
    auto item = Poison<MmsSampleResultV1>();
    CHECK(api.readSample(api.context, running, 0, &item) == MMS_E_CANCELLED && Unchanged(item));
    CHECK(api.releaseSamples(api.context, running) == MMS_OK);
    info = Poison<MmsSampleJobInfoV1>();
    CHECK(api.querySamples(api.context, running, &info) == MMS_E_NOT_FOUND && Unchanged(info));
    const auto replacement = Start(api, request);
    CHECK(api.release(api.context, source) == MMS_OK && store->HasLeases(client));
    SetEvent(gate->proceed);
    info = Complete(api, replacement);
    CHECK(info.requestId == request.requestId && info.succeeded == 2 && control->evaluations == 3);
    CHECK(api.releaseSamples(api.context, replacement) == MMS_OK);
    Drained(*store, client);
    CHECK(control->models.expired());
}

static void ReleaseAndRetire() {
    section = "progressive leases across in-flight job release and client retirement";
    for (const bool retire : {false, true}) {
        auto control = std::make_shared<Control>();
        Gate second;
        EvaluationStore::Client client;
        // Hold just the second item inside the host. This leaves a real published
        // frame to borrow while cancellation races the remaining evaluation.
        EvaluationStore store(ChannelCapture(), 1, [&](const auto& query, uint64_t budget, auto& out) {
            auto result = SceneCapture(control)(query, budget, out);
            if (result != MMS_OK) return result;
            auto source = std::make_shared<EvaluationSceneSourceData>(*out);
            source->evaluate = [evaluate = source->evaluate, &second](const auto& time, auto bytes, auto scratch, auto& frame) {
                if (time.Frame() == 2. && !second.Wait()) return MMS_E_FAILED;
                return evaluate(time, bytes, scratch, frame);
            };
            out = std::move(source);
            return MMS_OK;
        });
        const auto api = Bind(store, client);
        const auto source = Capture(api);
        const MmsSampleTimeV1 times[]{At(11, 1, 30), At(22, 2, 30), At(33, 3, 30)};
        const auto request = Batch(api, source, times);
        const auto job = Start(api, request);
        CHECK(WaitForSingleObject(second.ready, 5000) == WAIT_OBJECT_0);
        const auto first = Read(api, job, 0, 11, MMS_OK);
        auto next = Poison<MmsSampleResultV1>();
        CHECK(api.readSample(api.context, job, 1, &next) == MMS_E_NOT_READY && Unchanged(next));
        MmsSampleJobInfoV1 info{};
        CHECK(api.querySamples(api.context, job, &info) == MMS_OK && info.state == MMS_SAMPLE_RUNNING &&
              info.completed == 1 && info.succeeded == 1);
        if (retire) {
            const auto queued = Start(api, request);
            store.Retire(client);
            CHECK(api.querySamples(api.context, job, &info) == MMS_E_NOT_READY);
            MmsHandle denied = sentinel;
            CHECK(api.requestSamples(api.context, &request, &denied) == MMS_E_NOT_READY && denied == sentinel);
            CHECK(api.readSample(api.context, job, 0, &next) == MMS_E_NOT_READY && Unchanged(next));
            CHECK(api.cancelSamples(api.context, queued) == MMS_E_NOT_READY);
        } else {
            CHECK(api.releaseSamples(api.context, job) == MMS_OK);
            CHECK(api.readSample(api.context, job, 1, &next) == MMS_E_NOT_FOUND && Unchanged(next));
            MmsEvaluationScenePoseV1 pose{};
            CHECK(api.readBonePose(api.context, first.frame, 0, 0, &pose) == MMS_OK && PoseMatches(pose, 1., 3, 0, 0));
        }
        CHECK(api.release(api.context, source) == MMS_OK && api.release(api.context, first.frame) == MMS_OK);
        CHECK(store.HasLeases(client));
        SetEvent(second.proceed);
        Drained(store, client);
        CHECK(control->evaluations == 2 && control->models.expired());
    }
}

static void Run() {
    Admission();
    FrozenTimeAndLeases();
    PartialResults();
    QueueAndCancel();
    ReleaseAndRetire();
}
} // namespace evaluation_samples_checks
