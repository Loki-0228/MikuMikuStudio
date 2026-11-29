struct SamplerDefaultsProbe {
    const MmsHostV1* host = nullptr;
    MmsDx12SamplerDefaultsApiV1 service{};
    MmsDx12SamplerSnapshotApiV1 snapshot{};
    MmsDx12ViewportApiV1 viewport{};
    std::array<MmsDx12SamplerDefaultsV1,20> last{};
    bool reported = false;
    static MmsResult MMS_CALL Read(void* user, const MmsDx12ViewportFrameV1* frame) {
        auto& p = *static_cast<SamplerDefaultsProbe*>(user);
        std::array<MmsDx12SamplerDefaultsV1,20> values{};
        for (unsigned i = 0; i < values.size(); ++i) {
            auto& v = values[i];
            v.h = Header<MmsDx12SamplerDefaultsV1>();
            const auto stage = i < 16 ? MMS_DX12_SAMPLER_STAGE_PIXEL : MMS_DX12_SAMPLER_STAGE_VERTEX;
            const auto slot = i < 16 ? i : i - 16;
            if (p.service.readDefaults(p.service.context,frame,stage,slot,&v) != MMS_OK) {
                p.host->log(p.host->context,3,Text("sampler defaults unavailable for native frame"));
                return MMS_E_FAILED;
            }
            if (p.snapshot.readCurrent) {
                MmsDx12SamplerDefaultsV1 current{Header<MmsDx12SamplerDefaultsV1>()};
                if (p.snapshot.readCurrent(p.snapshot.context,stage,slot,&current) != MMS_OK ||
                    std::memcmp(&current,&v,sizeof(v)) != 0) return MMS_E_FAILED;
            }
        }
        if (!p.reported || std::memcmp(values.data(),p.last.data(),sizeof(values))) {
            p.last = values;
            p.reported = true;
            for (unsigned i = 0; i < values.size(); ++i) {
                const auto& v = values[i];
                char line[120]{};
                std::snprintf(line,sizeof(line),"sampler defaults %s%u = %u/%u/%u/%u",
                              i < 16 ? "PS" : "VS", i < 16 ? i : i-16,
                              v.minFilter,v.magFilter,v.mipFilter,v.maxAnisotropy);
                p.host->log(p.host->context,1,Text(line));
            }
            p.host->log(p.host->context,1,Text("sampler defaults read all 20 slots"));
        }
        return MMS_OK;
    }
    MmsResult Start(const MmsHostV1& h, bool absent) {
        host = &h;
        wchar_t expected[16]{};
        if (GetEnvironmentVariableW(L"MMS_TEST_DX12_SAMPLER_SNAPSHOT_PROBE",expected,16)) {
            const auto status = h.queryService(h.context,Text(MMS_DX12_SAMPLER_SNAPSHOT_SERVICE),1,0,sizeof(snapshot),&snapshot);
            if (wcscmp(expected,L"absent") == 0) {
                if (status != MMS_E_NOT_FOUND || snapshot.readCurrent) return MMS_E_FAILED;
                h.log(h.context,1,Text("sampler snapshot optional service absent"));
            } else {
                MmsDx12SamplerDefaultsV1 initial{Header<MmsDx12SamplerDefaultsV1>()};
                if (status != MMS_OK || !snapshot.readCurrent ||
                    snapshot.readCurrent(snapshot.context,0,1,&initial) != MMS_OK) return MMS_E_FAILED;
                char message[120]{};
                std::snprintf(message,sizeof(message),"sampler snapshot at plugin start PS1 = %u/%u/%u/%u",
                    initial.minFilter,initial.magFilter,initial.mipFilter,initial.maxAnisotropy);
                h.log(h.context,1,Text(message));
            }
        }
        const auto result = h.queryService(h.context,Text(MMS_DX12_SAMPLER_DEFAULTS_SERVICE),1,0,sizeof(service),&service);
        if (absent) {
            if (result != MMS_E_NOT_FOUND) return MMS_E_FAILED;
            h.log(h.context,1,Text("sampler defaults optional service absent"));
            return MMS_OK;
        }
        if (result != MMS_OK || h.queryService(h.context,Text(MMS_DX12_VIEWPORT_SERVICE),1,0,
                sizeof(viewport),&viewport) != MMS_OK) return MMS_E_FAILED;
        if (viewport.setCallbacks(viewport.context,[](void*,const MmsDx12ViewportFrameV1*) { return MmsResult(MMS_OK); },
                [](void*,uint64_t) {},this) != MMS_OK) return MMS_E_FAILED;
        return viewport.setPreprocess(viewport.context, Read, this);
    }
};
