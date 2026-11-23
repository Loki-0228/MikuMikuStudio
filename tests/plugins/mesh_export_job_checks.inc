namespace mesh_export_job_checks {
struct Writer final : MeshExportWriter {
    Gate* append;
    Gate* publish;
    Writer(Gate* a, Gate* p) : append(a), publish(p) {}
    MmsResult Append(const EvaluationSceneFrameData&) override {
        return !append || append->Wait() ? MMS_OK : MMS_E_FAILED;
    }
    MmsResult Publish(uint32_t& meshes) override {
        if (publish && !publish->Wait()) return MMS_E_FAILED;
        meshes = 1;
        return MMS_OK;
    }
};
static Gate* appendGate = nullptr;
static Gate* publishGate = nullptr;
static MmsResult Open(const EvaluationSceneSourceData&, const fs::path&, const std::vector<uint32_t>& models,
    const MmsAlembicExportV1&, const mikumikustudio::recording_output_path::Selection* approved,
    std::unique_ptr<MeshExportWriter>& writer) {
    if (!approved || models != std::vector<uint32_t>{0}) return MMS_E_FAILED;
    writer = std::make_unique<Writer>(appendGate, publishGate);
    return MMS_OK;
}

static void Run() {
    section = "mesh export jobs queue ownership, cancellation and retirement";
    auto control = std::make_shared<Control>();
    EvaluationStore::Client a, b;
    EvaluationStore store(ChannelCapture(), 1, SceneCapture(control), MeshSceneCapture(control),
        {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, Open);
    a.owner = b.owner = &store;
    const auto meshA = store.Api15(a), meshB = store.Api15(b);
    const auto apiA = store.MeshExportApi11(a), apiB = store.MeshExportApi11(b);
    const auto ctxA = apiA.base.context, ctxB = apiB.base.context;
    const auto path = (fs::temp_directory_path() / (L"mms-export-job-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()) + L".abc")).u8string();
    const auto capture = [&](const MmsEvaluationApiV1_5& mesh) {
        MmsHandle handle = 0;
        const auto query = SceneQuery();
        CHECK(mesh.createMeshSceneSource(mesh.context, &query, &handle) == MMS_OK);
        return handle;
    };
    const auto submit = [&](const MmsMeshExportApiV1_1& api, MmsHandle source) {
        uint32_t index = 0;
        auto destination = path;
        const MmsAlembicExportV1 request{Header<MmsAlembicExportV1>(), source, {destination.data(), destination.size()},
            {&index, 1, sizeof(index), 1}, 0, 1, 30, 0, 0};
        MmsHandle job = 0;
        CHECK(api.submitAlembic(api.base.context, &request, &job) == MMS_OK && job != source);
        std::fill(destination.begin(), destination.end(), 'X');
        index = UINT32_MAX;
        return job;
    };
    const auto query = [](const MmsMeshExportApiV1_1& api, MmsHandle job) {
        MmsMeshExportJobInfoV1 value{};
        CHECK(api.queryJob(api.base.context, job, &value) == MMS_OK && HeaderOk(value));
        return value;
    };
    const auto terminal = [&](const MmsMeshExportApiV1_1& api, MmsHandle job) {
        const auto deadline = GetTickCount64() + 5000;
        for (;;) {
            const auto value = query(api, job);
            if (value.state >= MMS_MESH_EXPORT_SUCCEEDED) return value;
            CHECK(GetTickCount64() < deadline);
            Sleep(1);
        }
    };

    Gate append, publish;
    appendGate = &append;
    const auto sourceA = capture(meshA), sourceB = capture(meshB);
    const auto jobA = submit(apiA, sourceA);
    CHECK(meshA.release(meshA.context, sourceA) == MMS_OK);
    CHECK(WaitForSingleObject(append.ready, 5000) == WAIT_OBJECT_0);
    CHECK(query(apiA, jobA).state == MMS_MESH_EXPORT_RUNNING);
    const auto jobB = submit(apiB, sourceB);
    auto value = Poison<MmsMeshExportJobInfoV1>();
    CHECK(apiA.queryJob(ctxA, jobB, &value) == MMS_E_NOT_FOUND && Unchanged(value));
    CHECK(apiA.cancelJob(ctxA, jobB) == MMS_E_NOT_FOUND);
    CHECK(query(apiB, jobB).state == MMS_MESH_EXPORT_QUEUED);
    CHECK(apiB.releaseJob(ctxB, jobB) == MMS_E_BUSY);
    CHECK(apiB.cancelJob(ctxB, jobB) == MMS_OK);
    value = query(apiB, jobB);
    CHECK(value.state == MMS_MESH_EXPORT_CANCELLED && value.completed == 0 && value.result == MMS_E_CANCELLED);
    CHECK(apiB.releaseJob(ctxB, jobB) == MMS_OK);
    const auto queuedForRetirement = submit(apiB, sourceB);
    CHECK(meshB.release(meshB.context, sourceB) == MMS_OK);
    store.Retire(b);
    CHECK(!store.HasLeases(b) && apiB.releaseJob(ctxB, queuedForRetirement) == MMS_E_NOT_FOUND);
    CHECK(apiA.cancelJob(ctxA, jobA) == MMS_OK);
    CHECK(query(apiA, jobA).flags == MMS_MESH_EXPORT_CANCEL_REQUESTED);
    SetEvent(append.proceed);
    value = terminal(apiA, jobA);
    CHECK(value.state == MMS_MESH_EXPORT_CANCELLED && value.result == MMS_E_CANCELLED && !store.HasLeases(a));
    CHECK(apiA.releaseJob(ctxA, jobA) == MMS_OK);

    appendGate = nullptr;
    publishGate = &publish;
    const auto nextSource = capture(meshA);
    const auto nextJob = submit(apiA, nextSource);
    CHECK(meshA.release(meshA.context, nextSource) == MMS_OK);
    CHECK(WaitForSingleObject(publish.ready, 5000) == WAIT_OBJECT_0);
    value = query(apiA, nextJob);
    CHECK(value.state == MMS_MESH_EXPORT_PUBLISHING && value.completed == value.total);
    CHECK(apiA.cancelJob(ctxA, nextJob) == MMS_E_BUSY);
    SetEvent(publish.proceed);
    value = terminal(apiA, nextJob);
    CHECK(value.state == MMS_MESH_EXPORT_SUCCEEDED && value.result == MMS_OK && value.meshes == 1);
    CHECK(!store.HasLeases(a) && apiA.releaseJob(ctxA, nextJob) == MMS_OK);

    Gate closing;
    appendGate = &closing;
    publishGate = nullptr;
    const auto closingSource = capture(meshA);
    const auto closingJob = submit(apiA, closingSource);
    CHECK(meshA.release(meshA.context, closingSource) == MMS_OK);
    CHECK(WaitForSingleObject(closing.ready, 5000) == WAIT_OBJECT_0);
    std::thread retire([&] { store.Retire(a); });
    const auto deadline = GetTickCount64() + 5000;
    while (apiA.queryJob(ctxA, closingJob, &value) == MMS_OK) {
        CHECK(GetTickCount64() < deadline);
        Sleep(1);
    }
    SetEvent(closing.proceed);
    retire.join();
    CHECK(!store.HasLeases(a) && apiA.releaseJob(ctxA, closingJob) == MMS_E_NOT_FOUND);
    appendGate = nullptr;
}
}
