struct DepthTransferRead {
    MmsDx12DepthTransferApiV1 reader{};
    MmsDx12DepthTransferV1* output = nullptr;
    const MmsDx12ViewportFrameV1* alternateFrame = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    DXGI_SAMPLE_DESC samples{4, 0};
    bool worker = false;
    static MmsResult MMS_CALL Record(void* user, const MmsDx12ViewportFrameV1* frame) {
        auto& r = *static_cast<DepthTransferRead*>(user);
        const auto read = [&] { return r.reader.readPolicy(r.reader.context, r.alternateFrame ? r.alternateFrame : frame,
                                                          r.format, r.samples, r.output); };
        if (!r.worker) return read();
        MmsResult result = MMS_E_FAILED;
        std::thread t([&] { result = read(); });
        t.join();
        return result;
    }
};

static void ViewportServiceCase(const fs::path& base, const fs::path& fixture, bool absent, bool sampler, bool history) {
    fs::path dlls[2];
    for (unsigned i = 0; i < 2; ++i) {
        const auto package = base / "PLUGINS" / std::to_string(i);
        CHECK(fs::create_directories(package));
        const std::string entry = "depth-client-" + std::to_string(i) + ".dll";
        dlls[i] = package / entry;
        CHECK(fs::copy_file(fixture, dlls[i]));
        auto manifest = FixtureManifest("org.example.transfer-" + std::to_string(i));
        manifest.replace(manifest.find("lifecycle.dll"), sizeof("lifecycle.dll") - 1, entry);
        Write(package / "plugin.json", manifest);
    }
    Manager manager(base / "data", [](const std::string& message) { std::cout << message << '\n'; });
    manager.Load(base / "PLUGINS");
    const auto clients = manager.Status();
    CHECK(clients.size() == 2);
    TestServiceQuery query[2]{};
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(clients[i].stage == "started");
        const auto mod = GetModuleHandleW(dlls[i].make_preferred().c_str());
        CHECK(mod != nullptr);
        query[i] = reinterpret_cast<TestServiceQuery>(GetProcAddress(mod, "MmsTestQueryService"));
        CHECK(query[i] != nullptr);
    }
    MmsDx12ViewportApiV1 vp{};
    const auto existing = query[0](MMS_DX12_VIEWPORT_SERVICE, 1, 0, sizeof(vp), &vp);
    CHECK(existing == MMS_OK || (absent && existing == MMS_E_NOT_FOUND));
    if (existing == MMS_OK) {
        CHECK(vp.h.size == sizeof(vp) && vp.h.major == 1 && vp.h.minor == 0);
        CHECK(vp.readSceneSamples && vp.setLayerProducer && vp.publishLayer);
        MmsDx12ViewportApiV1 rejected{};
        CHECK(query[0](MMS_DX12_VIEWPORT_SERVICE, 1, 0, sizeof(vp) - 1, &rejected) == MMS_E_ARGUMENT);
        CHECK(query[0](MMS_DX12_VIEWPORT_SERVICE, 1, 1, sizeof(vp), &rejected) == MMS_E_VERSION);
        CHECK(!rejected.h.size && !rejected.context && !rejected.publishLayer);
    }
    if (history) {
        ExportHistoryCase(manager, query, vp, absent);
        CHECK(manager.Stop());
        return;
    }
    if (sampler) {
        SamplerDefaultsCase(manager, query, vp, absent);
        CHECK(manager.Stop());
        return;
    }
    struct GuardedTable { MmsDx12DepthTransferApiV1 api; uint64_t guard; } table{{}, UINT64_C(0x68e123abef)};
    const auto pristine = table;
    const auto negotiate = [&](uint32_t major, uint32_t minor, uint32_t bytes) {
        return query[0](MMS_DX12_DEPTH_TRANSFER_SERVICE, major, minor, bytes, &table);
    };
    if (absent) {
        CHECK(negotiate(1, 0, sizeof(table)) == MMS_E_NOT_FOUND);
        CHECK(!std::memcmp(&table, &pristine, sizeof(table)));
        CHECK(manager.Stop());
        std::cout << "absent depth transfer service, existing viewport query=" << existing << '\n';
        return;
    }
    CHECK(negotiate(2, 0, sizeof(table)) == MMS_E_VERSION);
    CHECK(negotiate(1, 1, sizeof(table)) == MMS_E_VERSION);
    CHECK(negotiate(1, 0, sizeof(table.api) - 1) == MMS_E_ARGUMENT);
    CHECK(!std::memcmp(&pristine, &table, sizeof(table)));
    CHECK(negotiate(1, 0, sizeof(table)) == MMS_OK && table.guard == pristine.guard);
    CHECK(table.api.h.size == sizeof(table.api) && table.api.h.major == 1 && !table.api.h.minor && table.api.readPolicy);
    MmsDx12DepthTransferApiV1 foreign{};
    CHECK(query[1](MMS_DX12_DEPTH_TRANSFER_SERVICE, 1, 0, sizeof(foreign), &foreign) == MMS_OK && foreign.context != table.api.context);

    struct GuardedPolicy { MmsDx12DepthTransferV1 value; uint64_t guard; } output{};
    output.value.h = {sizeof(output), 1, 0};
    output.guard = UINT64_C(0x5aa53931);
    const auto old = output;
    DepthTransferRead read{table.api, &output.value};
    MmsDx12ViewportFrameV1 frame{}, other{};
    const MmsDx12EffectClocksV1 clocks{};
    const MmsDx12SceneStateV1 initial{};
    CHECK(vp.setCallbacks(vp.context, DepthTransferRead::Record, [](void*, uint64_t) {}, &read) == MMS_OK);
    CHECK(vp.setPreprocess(vp.context, DepthTransferRead::Record, &read) == MMS_OK);
    CHECK(vp.setFramePrepare(vp.context, DepthTransferRead::Record, &read) == MMS_OK);
    struct Measurement {
        unsigned calls = 0;
        DXGI_FORMAT format{};
        DXGI_SAMPLE_DESC samples{};
        MmsResult result = MMS_OK;
    } measurement;
    Dx12SceneTargetSink sink{&measurement, nullptr, initial, nullptr};
    const auto pre = [&] { return manager.RecordDx12ViewportPreprocess(frame, clocks, &sink, nullptr); };
    CHECK(read.reader.readPolicy(read.reader.context, &frame, read.format, read.samples, read.output) == MMS_E_NOT_READY);
    CHECK(pre() == MMS_E_NOT_READY);
    sink.readDepthTransfer = [](void* context, DXGI_FORMAT format, DXGI_SAMPLE_DESC samples, MmsDx12DepthTransferV1* policy) {
        auto& m = *static_cast<Measurement*>(context);
        ++m.calls; m.format = format; m.samples = samples;
        if (policy->h.size != sizeof(*policy) || policy->h.major != 1 || policy->h.minor) return MmsResult(MMS_E_ARGUMENT);
        policy->depthExpand = MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE;
        policy->stencilExpand = MMS_DX12_DEPTH_TRANSFER_KEEP;
        policy->depthResolve = MMS_DX12_DEPTH_TRANSFER_AVERAGE;
        policy->stencilResolve = MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE;
        policy->stencilSample = samples.Count - 1;
        return m.result;
    };
    read.reader = foreign; CHECK(pre() == MMS_E_NOT_READY); read.reader = table.api;
    read.alternateFrame = &other; CHECK(pre() == MMS_E_NOT_READY); read.alternateFrame = nullptr;
    read.worker = true; CHECK(pre() == MMS_E_THREAD); read.worker = false;
    read.output = nullptr; CHECK(pre() == MMS_E_ARGUMENT); read.output = &output.value;
    output.value.h.size = sizeof(output.value) - 1; CHECK(pre() == MMS_E_ARGUMENT); output = old;
    output.value.h.minor = 1; CHECK(pre() == MMS_E_VERSION); output = old;
    for (const auto format : {DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R24G8_TYPELESS}) {
        read.format = format; CHECK(pre() == MMS_E_ARGUMENT);
    }
    read.format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    for (UINT count : {0u, 1u, 33u}) { read.samples.Count = count; CHECK(pre() == MMS_E_ARGUMENT); }
    read.samples = {2, 7};
    CHECK(!measurement.calls && !std::memcmp(&output, &old, sizeof(old)));
    const MmsSpan span{};
    const MmsDx12SceneTargetsV1 targets{};
    CHECK(manager.RecordDx12ViewportPass(frame, clocks, span, span, targets, span, nullptr) == MMS_E_NOT_READY);
    measurement.result = MMS_E_UNSUPPORTED;
    CHECK(pre() == MMS_E_UNSUPPORTED && measurement.calls == 1 && !std::memcmp(&output, &old, sizeof(old)));
    measurement.result = MMS_OK;
    for (const auto format : {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_D24_UNORM_S8_UINT,
                              DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT}) {
        for (UINT count : {2u, 4u, 8u}) {
            read.format = format; read.samples.Count = count;
            CHECK(pre() == MMS_OK);
            CHECK(measurement.format == format && measurement.samples.Count == count && measurement.samples.Quality == 7);
            CHECK(output.value.depthExpand == MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE && output.value.stencilExpand == MMS_DX12_DEPTH_TRANSFER_KEEP);
            CHECK(output.value.depthResolve == MMS_DX12_DEPTH_TRANSFER_AVERAGE && output.value.stencilResolve == MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE);
            CHECK(output.value.stencilSample == count - 1 && output.guard == old.guard);
        }
    }
    CHECK(manager.PrepareDx12ViewportFrame(frame, clocks, &sink, nullptr) == MMS_OK);
    CHECK(measurement.calls == 14);
    CHECK(manager.Stop());
}
