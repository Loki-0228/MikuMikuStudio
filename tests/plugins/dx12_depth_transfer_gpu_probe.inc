struct DepthTransferGpuProbe {
    const MmsHostV1* host = nullptr;
    MmsDx12DepthTransferApiV1 api{};
    MmsDx12ViewportApiV1 viewport{};
    MmsDx12DepthTransferV1 policies[6]{};
    uint64_t generation = 0;
    uint32_t frames = 0, firstSlot = 0;
    bool failed = false;

    MmsResult Fail(const char* reason) {
        if (!failed) host->log(host->context, 3, Text(reason));
        failed = true;
        return MMS_E_FAILED;
    }
    static MmsResult MMS_CALL Pre(void* context, const MmsDx12ViewportFrameV1* frame) {
        auto& p = *static_cast<DepthTransferGpuProbe*>(context);
        if (p.failed || p.frames >= 2 || !frame->materialCount) return MMS_OK;
        if (p.generation != frame->deviceGeneration) {
            p.generation = frame->deviceGeneration;
            p.frames = 0;
        }
        if (!p.frames) p.firstSlot = frame->slot;
        else if (frame->slot == p.firstSlot) return MMS_OK;
        unsigned i = 0;
        for (auto format : {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_D24_UNORM_S8_UINT}) {
            for (UINT count : {2u, 4u, 8u}) {
                MmsDx12DepthTransferV1 value{Header<MmsDx12DepthTransferV1>()};
                if (p.api.readPolicy(p.api.context, frame, format, {count, 0}, &value) != MMS_OK)
                    return p.Fail("depth transfer calibrator returned no policy");
                if (!value.depthExpand || !value.depthResolve || value.depthResolve > MMS_DX12_DEPTH_TRANSFER_MAX ||
                    value.depthExpand > MMS_DX12_DEPTH_TRANSFER_MAX || value.stencilExpand > MMS_DX12_DEPTH_TRANSFER_MAX ||
                    value.stencilResolve > MMS_DX12_DEPTH_TRANSFER_MAX ||
                    (value.depthResolve == MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE && value.depthSample >= count) ||
                    (value.stencilResolve == MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE && value.stencilSample >= count))
                    return p.Fail("depth transfer returned an invalid mode or sample index");
                if (p.frames && std::memcmp(&p.policies[i], &value, sizeof(value)))
                    return p.Fail("depth transfer policy changed across frame slots");
                p.policies[i++] = value;
                char message[190]{};
                std::snprintf(message, sizeof(message), "depth transfer probe slot=%u frame=%u format=%u count=%u expand=%u/%u resolve=%u[%u]/%u[%u]",
                    frame->slot, p.frames, unsigned(format), count, value.depthExpand, value.stencilExpand, value.depthResolve,
                    value.depthSample, value.stencilResolve, value.stencilSample);
                p.host->log(p.host->context, 1, Text(message));
            }
        }
        ++p.frames;
        return MMS_OK;
    }
    static MmsResult MMS_CALL Post(void* context, const MmsDx12ViewportFrameV1* frame) {
        auto& p = *static_cast<DepthTransferGpuProbe*>(context);
        if (!p.failed && p.frames == 1 && frame->requestNextFrame) *frame->requestNextFrame = 1;
        if (!p.failed && p.frames == 2) {
            MmsDx12DepthTransferV1 output{Header<MmsDx12DepthTransferV1>(), UINT32_MAX};
            const auto before = output;
            if (p.api.readPolicy(p.api.context, frame, DXGI_FORMAT_D16_UNORM, {4, 0}, &output) != MMS_E_NOT_READY ||
                std::memcmp(&before, &output, sizeof(output))) return p.Fail("depth transfer post callback changed output");
            p.host->log(p.host->context, 1, Text("depth transfer probe complete across two slots"));
            ++p.frames;
        }
        return MMS_OK;
    }
    static void MMS_CALL Retire(void* context, uint64_t generation) {
        auto& p = *static_cast<DepthTransferGpuProbe*>(context);
        if (p.generation == generation) { p.generation = 0; p.frames = 0; }
    }
    MmsResult Start(const MmsHostV1& h, bool absent) {
        host = &h;
        const auto r = h.queryService(h.context, Text(MMS_DX12_DEPTH_TRANSFER_SERVICE), 1, 0, sizeof(api), &api);
        if (absent) {
            if (r != MMS_E_NOT_FOUND) return Fail("unexpected optional depth transfer service");
            h.log(h.context, 1, Text("depth transfer probe confirmed optional service absent"));
            return MMS_OK;
        }
        if (r != MMS_OK || h.queryService(h.context, Text(MMS_DX12_VIEWPORT_SERVICE), 1, 0, sizeof(viewport), &viewport) != MMS_OK ||
            viewport.setCallbacks(viewport.context, Post, Retire, this) != MMS_OK) return MMS_E_FAILED;
        return viewport.setPreprocess(viewport.context, Pre, this);
    }
};
