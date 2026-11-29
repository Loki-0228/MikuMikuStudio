struct SamplerRead {
    MmsDx12SamplerDefaultsApiV1 api{};
    MmsDx12SamplerDefaultsV1 value{{sizeof(MmsDx12SamplerDefaultsV1),1,0}};
    bool foreignFrame = false, worker = false;
    uint32_t stage = 0, slot = 0;
    static MmsResult MMS_CALL Record(void* user, const MmsDx12ViewportFrameV1* frame) {
        auto& r = *static_cast<SamplerRead*>(user);
        const MmsDx12ViewportFrameV1 other{};
        const auto read = [&] {
            return r.api.readDefaults(r.api.context, r.foreignFrame ? &other : frame, r.stage, r.slot, &r.value);
        };
        if (!r.worker) return read();
        MmsResult result = MMS_E_FAILED;
        std::thread t([&] { result = read(); });
        t.join();
        return result;
    }
};

static void SamplerDefaultsCase(Manager& manager, const TestServiceQuery (&query)[2],
                                const MmsDx12ViewportApiV1& vp, bool absent) {
    SamplerRead r;
    MmsDx12SamplerSnapshotApiV1 snapshot{};
    const auto querySnapshot = [&](uint32_t major,uint32_t minor,uint32_t bytes) {
        return query[0](MMS_DX12_SAMPLER_SNAPSHOT_SERVICE,major,minor,bytes,&snapshot);
    };
    const auto service = [&](uint32_t major, uint32_t minor, uint32_t bytes) {
        return query[0](MMS_DX12_SAMPLER_DEFAULTS_SERVICE, major, minor, bytes, &r.api);
    };
    const auto emptyApi = r.api;
    if (absent) {
        CHECK(querySnapshot(1,0,sizeof(snapshot)) == MMS_E_NOT_FOUND);
        CHECK(service(1,0,sizeof(r.api)) == MMS_E_NOT_FOUND);
        CHECK(!std::memcmp(&r.api, &emptyApi, sizeof(r.api)));
        CHECK(!vp.h.size || (vp.h.size == 240 && vp.readSceneSamples));
        return;
    }
    CHECK(vp.h.size == 240 && vp.readSceneSamples);
    CHECK(service(1,1,sizeof(r.api)) == MMS_E_VERSION);
    CHECK(service(2,0,sizeof(r.api)) == MMS_E_VERSION);
    CHECK(service(1,0,sizeof(r.api)-1) == MMS_E_ARGUMENT);
    CHECK(!std::memcmp(&r.api, &emptyApi, sizeof(r.api)));
    CHECK(service(1,0,sizeof(r.api)) == MMS_OK && r.api.readDefaults);
    CHECK(querySnapshot(1,1,sizeof(snapshot)) == MMS_E_VERSION);
    CHECK(querySnapshot(2,0,sizeof(snapshot)) == MMS_E_VERSION);
    CHECK(querySnapshot(1,0,sizeof(snapshot)-1) == MMS_E_ARGUMENT);
    CHECK(!snapshot.h.size && !snapshot.context && !snapshot.readCurrent);
    CHECK(querySnapshot(1,0,sizeof(snapshot)) == MMS_OK && snapshot.h.size == sizeof(snapshot));
    CHECK(snapshot.readCurrent);
    const auto own = r.api;
    MmsDx12SamplerDefaultsApiV1 other{};
    CHECK(query[1](MMS_DX12_SAMPLER_DEFAULTS_SERVICE,1,0,sizeof(other),&other) == MMS_OK);
    CHECK(own.context != other.context);
    CHECK(vp.setCallbacks(vp.context, SamplerRead::Record, [](void*,uint64_t) {}, &r) == MMS_OK);
    CHECK(vp.setFramePrepare(vp.context, SamplerRead::Record, &r) == MMS_OK);
    CHECK(vp.setPreprocess(vp.context, SamplerRead::Record, &r) == MMS_OK);
    const MmsDx12SceneStateV1 initial{};
    const MmsDx12ViewportFrameV1 frame{};
    const MmsDx12EffectClocksV1 clocks{};
    Dx12SceneTargetSink sink{nullptr,nullptr,initial,nullptr};
    const auto pre = [&] { return manager.RecordDx12ViewportPreprocess(frame, clocks, &sink, nullptr); };
    const auto pristine = r.value;
    CHECK(r.api.readDefaults(r.api.context,&frame,0,0,&r.value) == MMS_E_NOT_READY);
    CHECK(pre() == MMS_E_NOT_READY);
    mikumikustudio::SamplerDefaults states;
    sink.samplerDefaults = &states;
    const auto current = [&](uint32_t stage,uint32_t slot) {
        return snapshot.readCurrent(snapshot.context,stage,slot,&r.value);
    };
    CHECK(current(0,1) == MMS_E_NOT_READY);
    manager.SetSamplerSnapshot(&states);
    CHECK(current(0,1) == MMS_E_NOT_READY);
    CHECK(current(2,0) == MMS_E_ARGUMENT && current(0,16) == MMS_E_ARGUMENT && current(1,4) == MMS_E_ARGUMENT);
    r.value.h.size--; CHECK(current(0,1) == MMS_E_ARGUMENT); r.value.h.size++;
    r.value.h.major++; CHECK(current(0,1) == MMS_E_VERSION); r.value.h.major--;
    CHECK(snapshot.readCurrent(nullptr,0,0,&r.value) == MMS_E_ARGUMENT);
    CHECK(snapshot.readCurrent(snapshot.context,0,0,nullptr) == MMS_E_ARGUMENT);
    MmsResult wrongThread = MMS_OK;
    std::thread worker([&]{ wrongThread = current(0,1); });
    worker.join();
    CHECK(wrongThread == MMS_E_THREAD && !std::memcmp(&r.value,&pristine,sizeof(pristine)));
    CHECK(pre() == MMS_E_NOT_READY);
    const MmsSpan span{};
    const MmsDx12SceneTargetsV1 targets{};
    CHECK(manager.RecordDx12ViewportPass(frame,clocks,span,span,targets,span,nullptr) == MMS_E_NOT_READY);
    r.api = other; CHECK(pre() == MMS_E_NOT_READY); r.api = own;
    r.foreignFrame = true; CHECK(pre() == MMS_E_NOT_READY); r.foreignFrame = false;
    r.worker = true; CHECK(pre() == MMS_E_THREAD); r.worker = false;
    r.stage = 2; CHECK(pre() == MMS_E_ARGUMENT);
    r.stage = 1; r.slot = 4; CHECK(pre() == MMS_E_ARGUMENT);
    r.stage = 0; r.slot = 16; CHECK(pre() == MMS_E_ARGUMENT);
    r.slot = 0; r.value.h.size--; CHECK(pre() == MMS_E_ARGUMENT); r.value.h.size++;
    r.value.h.major = 2; CHECK(pre() == MMS_E_VERSION); r.value.h.major = 1;
    CHECK(!std::memcmp(&r.value,&pristine,sizeof(r.value)));
    for (r.stage = 0; r.stage <= 1; ++r.stage) {
        const auto slots = r.stage == 0 ? states.pixel.size() : states.vertex.size();
        for (r.slot = 0; r.slot < slots; ++r.slot) {
            auto& slot = r.stage == 0 ? states.pixel[r.slot] : states.vertex[r.slot];
            slot = {2,1,0,1 + r.slot + 16 * r.stage,true};
        }
    }
    for (r.stage = 0; r.stage <= 1; ++r.stage) {
        const auto slots = r.stage == 0 ? states.pixel.size() : states.vertex.size();
        for (r.slot = 0; r.slot < slots; ++r.slot) {
            CHECK(pre() == MMS_OK && r.value.minFilter == 2 && r.value.magFilter == 1 && !r.value.mipFilter);
            CHECK(r.value.maxAnisotropy == 1 + r.slot + 16 * r.stage);
            const auto frameValue = r.value;
            r.value = pristine;
            CHECK(current(r.stage,r.slot) == MMS_OK && !std::memcmp(&frameValue,&r.value,sizeof(frameValue)));
        }
    }
    states.pixel[1] = {3,3,3,16,true};
    r.stage = 0; r.slot = 1;
    CHECK(manager.PrepareDx12ViewportFrame(frame,clocks,&sink,nullptr) == MMS_OK);
    CHECK(r.value.minFilter == 3 && r.value.magFilter == 3 && r.value.mipFilter == 3 && r.value.maxAnisotropy == 16);
    states.pixel[1] = {2,2,0,1,true};
    CHECK(current(0,1) == MMS_OK && r.value.mipFilter == 0 && r.value.maxAnisotropy == 1);
    manager.SetSamplerSnapshot(nullptr);
    const auto previous = r.value;
    CHECK(current(0,1) == MMS_E_NOT_READY && !std::memcmp(&previous,&r.value,sizeof(previous)));
}
