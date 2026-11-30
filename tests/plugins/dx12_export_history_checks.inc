struct ExportHistoryRead {
    MmsDx12ExportHistoryApiV1 api{};
    MmsDx12ExportHistoryV1 out{{sizeof(out), 1, 0}, 765};
    bool copyFrame = false;
    static MmsResult MMS_CALL Record(void* context, const MmsDx12ViewportFrameV1* frame) {
        auto& state = *static_cast<ExportHistoryRead*>(context);
        const auto copy = *frame;
        return state.api.readPreview(state.api.context, state.copyFrame ? &copy : frame, &state.out);
    }
};

static void ExportHistoryCase(Manager& manager, const TestServiceQuery (&query)[2],
                              const MmsDx12ViewportApiV1& vp, bool absent) {
    ExportHistoryRead probe;
    auto& api = probe.api;
    const auto service = [&](uint32_t major, uint32_t minor, uint32_t bytes) {
        return query[0](MMS_DX12_EXPORT_HISTORY_SERVICE,major,minor,bytes,&api);
    };
    if (absent) {
        CHECK(service(1,0,sizeof(api)) == MMS_E_NOT_FOUND && !api.readPreview);
        return;
    }
    CHECK(service(2,0,sizeof(api)) == MMS_E_VERSION);
    CHECK(service(1,1,sizeof(api)) == MMS_E_VERSION);
    CHECK(service(1,0,sizeof(api)-1) == MMS_E_ARGUMENT && !api.readPreview);
    CHECK(service(1,0,sizeof(api)) == MMS_OK && api.readPreview);
    const auto own = api;
    MmsDx12ExportHistoryApiV1 foreign{};
    CHECK(query[1](MMS_DX12_EXPORT_HISTORY_SERVICE,1,0,sizeof(foreign),&foreign) == MMS_OK);
    CHECK(foreign.context != own.context);
    CHECK(vp.setCallbacks(vp.context, ExportHistoryRead::Record, [](void*,uint64_t){}, &probe) == MMS_OK);
    CHECK(vp.setPreprocess(vp.context, ExportHistoryRead::Record, &probe) == MMS_OK);
    CHECK(vp.setFramePrepare(vp.context, ExportHistoryRead::Record, &probe) == MMS_OK);
    constexpr auto still = MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE;
    constexpr auto alpha = MMS_DX12_VIDEO_EXPORT_STILL_ALPHA;
    constexpr auto seq = MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE;
    CHECK(vp.setVideoExportModes(vp.context, still|alpha|seq) == MMS_OK);
    MmsDx12ViewportFrameV1 frame{};
    frame.deviceGeneration = 27;
    const MmsDx12EffectClocksV1 clocks{};
    const MmsSpan span{};
    const MmsDx12SceneTargetsV1 targets{};
    const MmsDx12VideoSampleInfoV1 sample{};
    const auto record = [&](bool exporting) {
        return manager.RecordDx12ViewportPass(frame,clocks,span,span,targets,span,exporting ? &sample : nullptr);
    };
    const auto read = [&] { return api.readPreview(api.context,&frame,&probe.out); };
    CHECK(read() == MMS_E_NOT_READY && probe.out.previewGeneration == 765);
    CHECK(api.readPreview(nullptr,&frame,&probe.out) == MMS_E_ARGUMENT);
    CHECK(api.readPreview(api.context,nullptr,&probe.out) == MMS_E_ARGUMENT);
    CHECK(api.readPreview(api.context,&frame,nullptr) == MMS_E_ARGUMENT);
    MmsResult workerResult = MMS_OK;
    std::thread worker([&]{ workerResult = read(); }); worker.join();
    CHECK(workerResult == MMS_E_THREAD);
    CHECK(record(false) == MMS_E_NOT_READY);
    CHECK(manager.BeginDx12VideoExport(27,still) == MMS_OK);
    CHECK(record(true) == MMS_E_NOT_READY);
    manager.EndDx12VideoExport(27);
    for (auto mode : {still, alpha}) {
        CHECK(manager.BeginDx12VideoExport(27,mode,18) == MMS_OK);
        CHECK(record(true) == MMS_OK && probe.out.previewGeneration == 18);
        CHECK(manager.RecordDx12ViewportPreprocess(frame,clocks,nullptr,&sample) == MMS_OK);
        CHECK(manager.PrepareDx12ViewportFrame(frame,clocks,nullptr,&sample) == MMS_OK);
        ++frame.deviceGeneration; CHECK(record(true) == MMS_E_NOT_READY); --frame.deviceGeneration;
        probe.copyFrame = true; CHECK(record(true) == MMS_E_NOT_READY); probe.copyFrame = false;
        api = foreign; CHECK(record(true) == MMS_E_NOT_READY); api = own;
        probe.out.h.size--; CHECK(record(true) == MMS_E_ARGUMENT); probe.out.h.size++;
        probe.out.h.minor++; CHECK(record(true) == MMS_E_VERSION); probe.out.h.minor--;
        CHECK(record(false) == MMS_E_NOT_READY);
        manager.AdvanceRefreshEpoch();
        CHECK(record(true) == MMS_E_NOT_READY);
        manager.EndDx12VideoExport(27);
        CHECK(record(true) == MMS_E_NOT_READY && read() == MMS_E_NOT_READY);
    }
    CHECK(manager.BeginDx12VideoExport(27,seq,18) == MMS_OK);
    CHECK(record(true) == MMS_E_NOT_READY);
    manager.EndDx12VideoExport(27);
}
