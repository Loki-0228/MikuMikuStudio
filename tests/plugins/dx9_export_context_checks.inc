struct Dx9ExportContextProbe {
    MmsDx9ExportContextApiV1 owner{}, foreign{};
    MmsDx9ExportContextV1 observed{};
    MmsResult foreignResult = MMS_OK;
    bool throwAfterRead = false;
    static MmsResult MMS_CALL Record(void* opaque, const MmsDx9SceneFrameV1*, uint32_t) {
        auto& probe = *static_cast<Dx9ExportContextProbe*>(opaque);
        probe.foreignResult = probe.foreign.readCurrent(probe.foreign.context, &probe.observed);
        const auto result = probe.owner.readCurrent(probe.owner.context, &probe.observed);
        if (probe.throwAfterRead) throw std::runtime_error("scene recorder failure");
        return result;
    }
};

static void Dx9ExportContextChecks(const fs::path& base, const fs::path& fixture) {
    fs::path dlls[2];
    for (size_t i = 0; i < 2; ++i) {
        const auto suffix = std::to_string(i);
        const auto package = base / "PLUGINS" / suffix;
        CHECK(fs::create_directories(package));
        const auto entry = "export-client-" + suffix + ".dll";
        dlls[i] = package / entry;
        CHECK(fs::copy_file(fixture, dlls[i]));
        auto manifest = ManifestText("org.example.export-client-" + suffix, entry);
        manifest.insert(manifest.find("],\"dependencies\""), ",{\"id\":\"" MMS_DX9_EXPORT_CONTEXT_SERVICE "\",\"major\":1,\"minMinor\":0}");
        Write(package / "plugin.json", manifest);
    }
    Manager manager(base / "data", [](const auto& message) { std::cout << message << '\n'; });
    manager.Load(base / "PLUGINS");
    CHECK(manager.Status().size() == 2);
    using Query = MmsResult (MMS_CALL *)(const char*, uint32_t, uint32_t, uint32_t, void*);
    Query query[2]{};
    for (size_t i = 0; i < 2; ++i) {
        CHECK(manager.Status()[i].stage == "started");
        const auto module = GetModuleHandleW(dlls[i].make_preferred().c_str());
        CHECK(module != nullptr);
        query[i] = reinterpret_cast<Query>(GetProcAddress(module, "MmsTestQueryService"));
        CHECK(query[i] != nullptr);
    }
    Dx9ExportContextProbe probe;
    const auto negotiate = [&](uint32_t major, uint32_t minor, uint32_t bytes) {
        return query[0](MMS_DX9_EXPORT_CONTEXT_SERVICE, major, minor, bytes, &probe.owner);
    };
    CHECK(negotiate(2, 0, sizeof(probe.owner)) == MMS_E_VERSION && !probe.owner.readCurrent);
    CHECK(negotiate(1, 1, sizeof(probe.owner)) == MMS_E_VERSION && !probe.owner.readCurrent);
    CHECK(negotiate(1, 0, sizeof(probe.owner)-1) == MMS_E_ARGUMENT && !probe.owner.readCurrent);
    CHECK(negotiate(1, 0, sizeof(probe.owner)) == MMS_OK && probe.owner.readCurrent);
    CHECK(query[1](MMS_DX9_EXPORT_CONTEXT_SERVICE, 1, 0, sizeof(probe.foreign), &probe.foreign) == MMS_OK);
    CHECK(probe.owner.context != probe.foreign.context);
    MmsDx9MaterialApiV1 material{};
    MmsDx9SceneApiV1 scene{};
    CHECK(query[0](MMS_DX9_MATERIAL_SERVICE, 1, 0, sizeof(material), &material) == MMS_OK);
    CHECK(query[0](MMS_DX9_SCENE_SERVICE, 1, 0, sizeof(scene), &scene) == MMS_OK);
    CHECK(material.setRecorder(material.context, [](void*, const MmsDx9MaterialDrawV1*) -> MmsResult {
        return MMS_OK;
    }, nullptr) == MMS_OK);
    CHECK(scene.setRecorder(scene.context, Dx9ExportContextProbe::Record, &probe) == MMS_OK);
    CHECK(scene.setFrameLifecycle(scene.context, 1) == MMS_OK);

    MmsDx9SceneFrameV1 frame{};
    frame.deviceGeneration = 17;
    MmsDx9ExportContextV1 expected{Header<MmsDx9ExportContextV1>()};
    expected.deviceGeneration = frame.deviceGeneration;
    probe.observed = expected;
    const auto read = [&] { return probe.owner.readCurrent(probe.owner.context, &probe.observed); };
    CHECK(probe.owner.readCurrent(nullptr, &probe.observed) == MMS_E_ARGUMENT);
    CHECK(probe.owner.readCurrent(probe.owner.context, nullptr) == MMS_E_ARGUMENT);
    const auto before = probe.observed;
    CHECK(read() == MMS_E_NOT_READY && !std::memcmp(&before, &probe.observed, sizeof(before)));
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = read(); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD && !std::memcmp(&before, &probe.observed, sizeof(before)));
    probe.observed.h.size--;
    CHECK(read() == MMS_E_ARGUMENT);
    probe.observed.h = Header<MmsDx9ExportContextV1>();
    probe.observed.h.minor++;
    CHECK(read() == MMS_E_VERSION);
    probe.observed.h = Header<MmsDx9ExportContextV1>();
    for (const auto mode : {MMS_DX9_EXPORT_MODE_PREVIEW, MMS_DX9_EXPORT_MODE_STILL,
            MMS_DX9_EXPORT_MODE_IMAGE_SEQUENCE, MMS_DX9_EXPORT_MODE_VIDEO, MMS_DX9_EXPORT_MODE_PREVIEW}) {
        expected.frameSerial = ++frame.frameSerial;
        expected.exportMode = mode;
        expected.isExport = mode != MMS_DX9_EXPORT_MODE_PREVIEW;
        expected.exportSessionId = expected.isExport ? expected.frameSerial + 30 : 0;
        expected.outputFrame = mode >= MMS_DX9_EXPORT_MODE_IMAGE_SEQUENCE ? 7 : 0;
        expected.sampleIndex = expected.isExport ? 2 : 0;
        for (auto phase : {MMS_DX9_SCENE_CAPTURE_FRAME, MMS_DX9_SCENE_GEOMETRY_BEGIN, MMS_DX9_SCENE_FRAME_FINISH}) {
            CHECK(manager.RecordDx9Scene(frame, phase, expected));
            CHECK(probe.foreignResult == MMS_E_NOT_READY);
            CHECK(!std::memcmp(&probe.observed, &expected, sizeof(expected)));
            CHECK(read() == MMS_E_NOT_READY);
        }
    }
    probe.throwAfterRead = true;
    CHECK(!manager.RecordDx9Scene(frame, MMS_DX9_SCENE_CAPTURE_FRAME, expected));
    CHECK(read() == MMS_E_NOT_READY);
    CHECK(manager.Stop());
    CHECK(read() == MMS_E_NOT_READY);
}
