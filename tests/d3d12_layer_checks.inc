void VertexHistoryChecks() {
    constexpr auto block = gpu::kVertexBlockSize;
    PackedVertexHistory history;
    std::vector<gpu::Vertex> packed, a(block + 3), b(block - 1);
    const auto models = a.size() + b.size();
    const auto gather = [&](uint64_t revision, bool replaceTail) {
        history.Update(packed, 0, a.data(), a.size(), revision);
        history.Update(packed, a.size(), b.data(), b.size(), revision);
        if (replaceTail) packed.resize(models + block);
        history.Finish(packed.size(), models, replaceTail, revision);
    };
    gather(1, true);
    Check(history.Blocks() == std::vector<uint64_t>({1, 1, 1, 1}), "initial history covers both models and the tail");
    a.back().weights[2] = 1.f;
    gather(2, false);
    Check(history.Blocks() == std::vector<uint64_t>({1, 2, 1, 1}) && packed[a.size()-1].weights[2] == 1.f,
          "unchanged second model cannot clear an edit in the shared block");
    b.front().additionalUv[3][3] = 2.f;
    b.back().type = 5;
    gather(3, false);
    Check(history.Blocks() == std::vector<uint64_t>({1, 3, 3, 1}) &&
          !std::memcmp(packed.data()+a.size(), b.data(), b.size()*sizeof(gpu::Vertex)),
          "model-local UV and soft overrides dirty the correct absolute blocks");
    gather(4, true);
    Check(history.Blocks() == std::vector<uint64_t>({1, 3, 4, 4}), "accessory refresh covers its partial boundary");
    packed.resize(a.size());
    history.Finish(a.size(), a.size(), true, 5);
    Check(history.Blocks() == std::vector<uint64_t>({1, 3}), "removing later models drops stale block history");
    gather(6, true);
    Check(history.Blocks() == std::vector<uint64_t>({1, 6, 6, 6}), "regrowth refreshes even a partially retained block");

    const std::vector<uint64_t> old{0, 1, 2, 3}, current{9, 9, 1, 2, 4};
    PackedVertexSource previous{1, 3, 40, 5, 8}, part{2, 4, 40, 5, 8};
    Check(part.Matches(previous, current, old), "unrelated model stamp changes leave this source valid");
    ++part.boneBase;
    Check(!part.Matches(previous, current, old), "changed packed bone offset invalidates model data");
    --part.boneBase;
    ++part.materialBase;
    Check(!part.Matches(previous, current, old), "changed material base invalidates model data");
    --part.materialBase;
    ++part.vertexBase;
    Check(!part.Matches(previous, current, old), "moved model cannot reuse a different source span");
    --part.vertexBase;
    ++part.last;
    Check(!part.Matches(previous, current, old), "a longer morph stamp requires a fresh model");
    const std::vector<uint64_t> original{11, 10, 71, 201, 1, 20, 72, 400, 2, 30, 73, 60, 1};
    std::vector<uint64_t> changed(original.begin() + 1, original.end());
    const std::vector<uint64_t> samples{0, 5, 0};
    PackedVertexSource tail{0, 12, 127, 10, 12}, saved{1, 13, 127, 10, 12};
    const auto prefix = [&] (const std::vector<uint64_t>& live) {
        return MatchingAccessoryPrefix(tail, changed, live, saved, original, samples);
    };
    Check(prefix(samples) == 3 && prefix({0, 6, 0}) == 1, "replay revision limits reuse to earlier accessories");
    for (unsigned field = 0; field < kAccessoryStampWords; ++field) {
        ++changed[4 + field];
        Check(prefix(samples) == 1, "changed slot, mesh, size or subsets invalidate the following suffix");
        --changed[4 + field];
    }
    tail.last = 8;
    Check(prefix({0, 5}) == 2 && prefix(samples) == 0, "tail shrink and malformed sample history");
    tail.last = 12;
    for (auto member : {&PackedVertexSource::vertexBase, &PackedVertexSource::boneBase,
                        &PackedVertexSource::materialBase}) {
        ++(tail.*member);
        Check(!prefix(samples), "an offset change invalidates the entire accessory tail");
        --(tail.*member);
    }
    std::swap_ranges(changed.begin(), changed.begin() + 4, changed.begin() + 4);
    Check(!prefix(samples), "reordered accessories do not reuse stale bones or materials");
    PackedVertexHistory suffix;
    suffix.Finish(4 * block, 0, true, 10);
    suffix.Finish(3 * block + 4, 2 * block + 3, true, 11);
    Check(suffix.Blocks() == std::vector<uint64_t>({10, 10, 11, 11}),
          "changed accessory suffix includes the partial block but preserves earlier blocks");
    suffix.Finish(2 * block + 3, 2 * block + 3, true, 12);
    suffix.Finish(4 * block, 2 * block + 3, true, 13);
    Check(suffix.Blocks() == std::vector<uint64_t>({10, 10, 13, 13}),
          "slot history covers a removed accessory that returns with the same length");
    std::puts("PASS partial vertex history, shared block boundaries, tail replacement and rebased models");
}

void IndexHistoryChecks() {
    dx12_detail::ViewportIndexHistory history;
    std::vector<unsigned> models{0, 1, 2}, packed;
    const auto observe = [&](uint64_t token, std::initializer_list<unsigned> suffix) {
        history.Begin(packed, &models, token);
        packed.insert(packed.end(), suffix);
        return history.Finish(packed, models.size());
    };
    const auto first = observe(1, {3, 4, 5});
    const auto firstModel = history.ModelIndexRevision();
    Check(first && observe(1, {3, 4, 5}) == first && packed.size() == 6,
          "prepared prefix is retained without duplicating the accessory tail");
    using Content = dx12_detail::IndexBufferContent;
    const auto start = [&](const Content& saved, const Content& current) {
        return saved.FirstChanged(current, history.ModelIndexCount(), packed.size());
    };
    const Content original{first, firstModel};
    Content uploaded{}, submitted{};
    Check(start(uploaded, original) == 0 && start(submitted, original) == 0,
          "new upload and device buffers require the complete stream");
    uploaded = submitted = original;
    Check(start(uploaded, original) == packed.size() && start(submitted, original) == packed.size(),
          "unchanged indices require neither an upload nor a device copy");
    const auto accessory = observe(1, {4, 3, 5});
    Check(accessory != first && observe(1, {4, 3, 5}) == accessory,
          "same-sized accessory edits invalidate the full index stream");
    const Content replacement{accessory, history.ModelIndexRevision()};
    Check(start(uploaded, replacement) == models.size() && start(submitted, replacement) == models.size(),
          "editing an accessory only transfers the suffix in each buffer");
    uploaded = replacement; // Recording aborted before the copy was submitted.
    Check(start(uploaded, replacement) == packed.size() && start(submitted, replacement) == models.size(),
          "retry must copy the pending accessory edit even after a successful upload");
    submitted = {}; // Sorting or replacing the device buffer invalidates only its contents.
    Check(start(uploaded, replacement) == packed.size() && start(submitted, replacement) == 0,
          "a sorted or reallocated target restores all authored indices from the clean upload");
    submitted = replacement;
    uploaded = {};
    Check(start(uploaded, replacement) == 0 && start(submitted, replacement) == packed.size(),
          "a replacement upload buffer must rebuild its prefix independently");
    const auto nextEdit = observe(1, {5, 4, 3});
    Check(nextEdit != accessory && start(original, {nextEdit, history.ModelIndexRevision()}) == models.size(),
          "a frame slot can skip multiple accessory revisions and retain its model prefix");
    const auto removed = observe(1, {});
    Check(removed != accessory && observe(1, {}) == removed && packed == models,
          "removing the last accessory drops all stale indices");
    const Content modelsOnly{removed, history.ModelIndexRevision()};
    Check(start(replacement, modelsOnly) == packed.size(),
          "deleting the entire accessory tail requires no transfer");

    Check(firstModel && history.ModelIndexRevision() == firstModel && history.ModelIndexCount() == models.size(),
          "prepared model topology survives same-sized edits and removal of accessories");
    models[0] = 2;
    history.Begin(packed, &models, 2); // Simulate an aborted Gather before Finish.
    const auto retry = observe(2, {});
    Check(retry != removed && observe(2, {}) == retry && packed == models,
          "retry must publish the new prefix even if gathering the previous frame failed");
    Check(history.ModelIndexRevision() != firstModel, "an aborted gather cannot publish stale model indices");
    const auto retriedModel = history.ModelIndexRevision();
    Check(start(modelsOnly, {retry, retriedModel}) == 0,
          "a same-size model edit invalidates the entire buffer on retry");
    models.push_back(1);
    const auto resized = observe(2, {});
    Check(resized != retry && packed == models, "a different model count cannot reuse a stale packed prefix");
    Check(history.ModelIndexRevision() != retriedModel && history.ModelIndexCount() == models.size(),
          "a changed prepared prefix length invalidates the model index revision");
    const auto unversioned = observe(0, {});
    const auto unversionedModel = history.ModelIndexRevision();
    models[1] = 2;
    const auto edited = observe(0, {});
    Check(edited != unversioned && observe(0, {}) == edited && packed == models,
          "zero worker revision always checks the actual model indices");
    history.Begin(packed, nullptr, 0);
    Check(packed.empty(), "synchronous packing drops all prior indices");
    packed = models;
    const auto editedModel = history.ModelIndexRevision();
    Check(editedModel != unversionedModel && history.Finish(packed, models.size()) == edited &&
          history.ModelIndexRevision() == editedModel, "synchronous packing checks the actual model prefix");
    const auto appended = observe(0, {4,5,6});
    Check(appended != edited && history.ModelIndexRevision() == editedModel &&
          observe(0, {6,5,4}) != appended && history.ModelIndexRevision() == editedModel &&
          observe(0, {}) != appended && history.ModelIndexRevision() == editedModel,
          "an unversioned accessory suffix cannot invalidate the model index revision");
    history.Begin(packed, nullptr, 0);
    packed = {1, 2, 3, 4};
    const auto synchronous = history.Finish(packed, models.size());
    Check(history.ModelIndexRevision() != editedModel, "same-sized synchronous model edit changes the index revision");
    Check(synchronous != edited && observe(2, {}) != synchronous && packed == models,
          "same-length synchronous edits and a return to prepared indices both reload the stream");
    // Even identical packed bytes can move the model/accessory boundary.
    history.Begin(packed, nullptr, 0);
    packed = {0,1,2,3,4,5};
    history.Finish(packed, 3);
    const auto split = history.ModelIndexRevision();
    history.Begin(packed, nullptr, 0);
    packed = {0,1,2,3,4,5};
    history.Finish(packed, 6);
    Check(history.ModelIndexRevision() != split && history.ModelIndexCount() == 6,
          "model prefix ownership changes independently of the packed bytes");
}

// Only intercept plugin dispatch. The host still creates, orders and submits
// the three sets of GPU commands, including the geometry preparation pass.
struct LayerProbe {
    using Buffer = Microsoft::WRL::ComPtr<ID3D12Resource>;
    inline static LayerProbe* active = nullptr;
    MMDApp& fixture;
    enum class OutlineCase { Off, OtherLayer, Beauty, EarlierLayer, LaterLayer, Preview, OtherPreview, FailedPreview };
    enum class EdgeChoice { Native, EmptyFx, EmptyOther, Hidden, Custom };
    enum class LightingCase { Off, Baseline, Indirect, MissingIndirect, ZeroStrength, Uncovered, WrongDepth, Direct,
                              SharedEdge, SeparateSurface };
    OutlineCase outlineCase = OutlineCase::Off;
    EdgeChoice edgeChoice = EdgeChoice::Native;
    LightingCase lightingCase = LightingCase::Off;
    std::array<Buffer, 4> lightingTextures;
    MmsDx12FrameLayerListV1 lightingLayers{};
    unsigned composites = 0, edgeSubmissions = 0;
    Buffer upload, readback, color, depth, cameraReadback;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> targets;
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> messages;
    std::string error;
    uint64_t revision = 0, surfaceRevision = 0, textureRevision = 0;
    unsigned samples = 0, calls = 0, deforms = 0, slots = 0, queries = 0;
    bool failAfterWrite = false;
    bool exportPost = false;
    bool observeTemporal = false;
    struct ExportStages {
        int32_t prepare, preprocess;
        unsigned prepared = 0, preprocessed = 0;
    };
    ExportStages* exportStages = nullptr;
    struct PlaybackClocks {
        struct Stamp {
            unsigned calls = 0;
            int32_t frame = 0;
            double seconds = 0;
            void Read(int32_t number, double time) noexcept { ++calls; frame = number; seconds = time; }
            bool Matches(int32_t number, double time) const noexcept {
                return calls == 1 && frame == number && seconds == time;
            }
        } layer, viewport, deformer;
        uint32_t flags = 0;
        uint64_t serial = 0, generation = 0;
        double delta = 0;
    };
    PlaybackClocks* clocks = nullptr;
    uint64_t previewGeneration = 0, pendingGeneration = 0;
    FrameCameraMatrices exportCamera{};
    unsigned exportSamples = 0;
    uint32_t temporalFlags = 0;
    float previousViewX = 0, previousJitterX = 0, jitterX = 0;
    uint32_t modelIndices = 0, modelSlot = 0;
    const mdl::ModelRecord* second = nullptr;
    uint64_t secondTopology = 0;
    std::array<uint32_t, 12> authored{};
    MmsObjectRef modelObject{};
    std::array<uint32_t, 3> accessoryIndices{};
    uint32_t accessoryElements = 3; // The fixture contributes one unshared triangle when visible.
    std::array<uint32_t, 3> movingFace{};
    float movingDepth = 0;
    struct Result {
        uint32_t indices[15];
        float marker;
        uint32_t beforeSort[6];
        MmsDx12SkinVertexV1 live, bind;
        MmsDx12SkinBoneV1 bone;
        float skinnedX;
    };
    static constexpr UINT alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    static constexpr UINT pixelOffset = (sizeof(Result) + alignment - 1) / alignment * alignment;

    explicit LayerProbe(MMDApp& app) : fixture(app) {
        Check(MH_Initialize() == MH_OK, "initialize layer callback probes");
        active = this;
        const auto hook = [](auto target, decltype(target) callback) {
            auto* address = reinterpret_cast<void*>(target);
            Check(MH_CreateHook(address, reinterpret_cast<void*>(callback), nullptr) == MH_OK &&
                  MH_EnableHook(address) == MH_OK, "install layer callback probe");
        };
        hook(&plugins::HasDx12LayerProducers, &HasLayer);
        hook(&plugins::RecordDx12LayerProducers, &Record);
        hook(&plugins::QueryDx12FrameLayer, &QueryLayer);
        hook(&plugins::QueryDx12FrameLayers, &QueryLayers);
        hook(&plugins::HasDx12ViewportPass, &HasViewport);
        hook(&plugins::HasDx12VideoExportPass, &HasVideoPass);
        hook(&plugins::HasDx12FramePrepare, &HasPrepare);
        hook(&plugins::PrepareDx12ViewportFrame, &Prepare);
        hook(&plugins::RecordDx12ViewportPreprocess, &Preprocess);
        hook(&plugins::IsDx12PathTracingPreview, &IsPathPreview);
        hook(&plugins::RecordDx12ViewportPass, &Preview);
        hook(&plugins::HasDx12MaterialSelectors, &HasSelector);
        hook(&plugins::SelectingDxfxMaterial, &IsDxfx);
        hook(&plugins::SelectDx12Material, &Select);
        hook(&plugins::HasDx12Postprocess, &HasPost);
        hook(&plugins::BeginDx12VideoExport, &BeginExport);
        hook(&plugins::RecordDx12Postprocess, &ReadComposite);
        hook(&plugins::HasGpuDx12Deformers, &HasDeformer);
        hook(&plugins::EvaluateGpuDx12Deformers, &Deform);
    }
    ~LayerProbe() {
        WaitD3D12Native();
        MH_Uninitialize();
        active = nullptr;
    }
    static bool HasViewport() noexcept {
        return active->exportStages || active->outlineCase >= OutlineCase::Preview;
    }
    static bool HasVideoPass(uint32_t mode) noexcept {
        return mode && active->exportPost && active->observeTemporal;
    }
    static bool HasPrepare(bool video) noexcept { return video && active->exportStages; }
    static int32_t Prepare(const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1&,
                           const plugins::Dx12SceneTargetSink* targets, const MmsDx12VideoSampleInfoV1* sample) noexcept {
        auto* stages = active->exportStages;
        if (!stages || !sample || !frame.isVideoExport || frame.commands) return MMS_E_ARGUMENT;
        if (stages->prepare == MMS_E_FAILED) {
            // Exercise the cleanup of an open borrowed list on early exit.
            MmsDx12GeometryAssetCommandsV1 assets{};
            if (!targets || !targets->readAssetCommands ||
                targets->readAssetCommands(targets->context, &assets) != MMS_OK || !assets.commands)
                return MMS_E_ARGUMENT;
        }
        ++stages->prepared;
        return stages->prepare;
    }
    static int32_t Preprocess(const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1&,
                              const plugins::Dx12SceneTargetSink*, const MmsDx12VideoSampleInfoV1* sample) noexcept {
        auto* stages = active->exportStages;
        if (!stages) return MMS_E_NOT_READY; // Same as integration without a plugin manager.
        if (!sample || !frame.isVideoExport || !frame.commands || !frame.colorRtv.ptr) return MMS_E_ARGUMENT;
        ++stages->preprocessed;
        if (active->cameraCase == CameraCase::IgnorePreprocess) return active->RecordCamera(frame);
        if (stages->preprocess == MMS_E_FAILED) {
            const float partial[]{1, 0, 1, 1};
            frame.commands->ClearRenderTargetView(frame.colorRtv, partial, 0, nullptr);
        }
        return stages->preprocess;
    }
    static bool HasLayer() noexcept {
        return active->clocks || (!HasViewport() && active->lightingCase != LightingCase::Baseline);
    }
    static bool HasSelector(uint32_t) noexcept { return active->edgeChoice != EdgeChoice::Native; }
    static bool IsDxfx() noexcept { return active->edgeChoice != EdgeChoice::EmptyOther; }
    static ID3D12PipelineState* Select(const MmsDx12MaterialDrawV1& draw, bool*, uint32_t mode) noexcept {
        if (mode != MMS_DX12_GEOMETRY_EDGE) return nullptr;
        const auto& program = draw.program;
        if (active->edgeChoice == EdgeChoice::Custom) {
            ID3D12PipelineState* pso = nullptr;
            if (SUCCEEDED(draw.device->CreateGraphicsPipelineState(draw.pipeline, IID_PPV_ARGS(&pso))))
                ++active->edgeSubmissions;
            return pso;
        }
        const auto result = active->edgeChoice == EdgeChoice::Hidden
            ? program.submit(program.context, nullptr, 0)
            : draw.submitExtended(program.context, nullptr, nullptr, nullptr, 0);
        if (result == MMS_OK) ++active->edgeSubmissions;
        return nullptr;
    }
    static bool IsPathPreview(bool) noexcept {
        return HasViewport() && active->outlineCase != OutlineCase::OtherPreview;
    }
    enum class CameraCase { Off, Baseline, Reject, Ignore, IgnorePreprocess, Retry };
    CameraCase cameraCase = CameraCase::Off;
    uint64_t cameraGeneration = 0;
    unsigned cameraCallbacks = 0;

    // Reject one color allocation after preflight, on this callback thread
    // only. Do not starve the device or change any other MinHook probe.
    struct CameraAllocationFault {
        static constexpr UINT width = 37, height = 19;
        inline static thread_local CameraAllocationFault* armed = nullptr;
        ID3D12Device* device = nullptr;
        void* method = nullptr;
        bool refused = false;
        static HRESULT STDMETHODCALLTYPE Allocate(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap,
                D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state,
                const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
            if (armed && !armed->refused && device == armed->device && desc &&
                desc->Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc->Width == width &&
                desc->Height == height && desc->Format == DXGI_FORMAT_B8G8R8A8_UNORM &&
                state == D3D12_RESOURCE_STATE_RENDER_TARGET) {
                armed->refused = true;
                if (out) *out = nullptr;
                return E_OUTOFMEMORY;
            }
            return original(device, heap, flags, desc, state, clear, iid, out);
        }
        inline static decltype(&Allocate) original = nullptr;

        void Arm(ID3D12Device* target) {
            device = target;
            auto* address = (*reinterpret_cast<void***>(target))[27]; // ID3D12Device::CreateCommittedResource
            Check(MH_CreateHook(address, reinterpret_cast<void*>(&Allocate),
                                reinterpret_cast<void**>(&original)) == MH_OK, "install camera allocation probe");
            method = address;
            Check(MH_EnableHook(method) == MH_OK, "enable camera allocation probe");
            armed = this;
        }
        ~CameraAllocationFault() {
            if (!method) return;
            armed = nullptr;
            MH_DisableHook(method);
            MH_RemoveHook(method);
        }
    };
    int32_t RecordCamera(const MmsDx12ViewportFrameV1& frame) noexcept try {
        ++cameraCallbacks;
        if (!cameraGeneration) cameraGeneration = frame.deviceGeneration;
        Check(cameraGeneration && frame.deviceGeneration == cameraGeneration && frame.recordSceneView &&
              frame.offscreen, "camera recording uses the expected device generation");
        if (cameraCase == CameraCase::Baseline) return MMS_E_FAILED;
        MmsDx12SceneViewV1 request{{sizeof(request), 1, 0}};
        request.width = CameraAllocationFault::width;
        request.height = CameraAllocationFault::height;
        request.samples = 1;
        for (unsigned i : {0u, 5u, 10u, 15u}) request.view[i] = request.projection[i] = 1.f;
        MmsDx12FrameLayerV1 image{{sizeof(image), 1, 0}};
        image.width = 123;
        const auto before = image;
        CameraAllocationFault fault;
        if (cameraCase != CameraCase::Retry) fault.Arm(frame.device);
        const auto result = frame.recordSceneView(frame.offscreen, &request, &image);
        if (cameraCase == CameraCase::Retry) {
            Check(result == MMS_OK && image.color && image.width == request.width && image.height == request.height,
                  "record a fresh camera after the rejected preview lists");
            return MMS_OK;
        }
        Check(fault.refused && result == MMS_E_FAILED && !std::memcmp(&image, &before, sizeof(image)),
              "mid-recording camera error preserves the output");
        return cameraCase == CameraCase::Reject ? result : MMS_OK;
    } catch (const std::exception& e) {
        error = e.what();
        return MMS_E_FAILED;
    }
    static int32_t Preview(const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1&,
                          const MmsSpan&, const MmsSpan&, const MmsDx12SceneTargetsV1&, const MmsSpan&,
                          const MmsDx12VideoSampleInfoV1*) noexcept {
        if (active->clocks) {
            active->clocks->viewport.Read(frame.timelineFrame, frame.timelineSeconds);
            return MMS_OK;
        }
        if (frame.isVideoExport) {
            if (active->cameraCase != CameraCase::Off) return active->RecordCamera(frame);
            MmsDx12FrameTemporalDataV1 data{{sizeof(data), 1, 0}};
            if (!frame.queryData || !frame.requestNextFrame || *frame.requestNextFrame ||
                frame.queryData(frame.frameDataContext, MMS_DX12_FRAME_DATA_TEMPORAL, &data, sizeof(data)) != MMS_OK ||
                !(data.flags & MMS_DX12_FRAME_TEMPORAL_DISCONTINUITY) || data.historyColor || data.historyDepth)
                return MMS_E_FAILED;
            active->pendingGeneration = frame.deviceGeneration;
            auto& camera = active->exportCamera;
            if (!active->exportSamples) {
                std::copy_n(frame.world, 16, camera.world);
                std::copy_n(frame.view, 16, camera.view);
                std::copy_n(frame.projection, 16, camera.projection);
            } else if (!std::equal(frame.world, frame.world + 16, camera.world) ||
                       !std::equal(frame.view, frame.view + 16, camera.view) ||
                       !std::equal(frame.projection, frame.projection + 16, camera.projection)) {
                return MMS_E_FAILED;
            }
            ++active->exportSamples;
            *frame.requestNextFrame = 1;
            return MMS_OK;
        }
        if (active->outlineCase == OutlineCase::FailedPreview) {
            MmsDx12FrameRaytracingDataV1 rt{{sizeof(rt), 1, 0}};
            if (frame.queryData(frame.frameDataContext, MMS_DX12_FRAME_DATA_RAYTRACING, &rt, sizeof(rt)) != MMS_OK ||
                (rt.raytracingTier >= D3D12_RAYTRACING_TIER_1_1 && !(rt.flags & MMS_DX12_FRAME_RT_TLAS)))
                active->error = "failed preview could not record its own TLAS";
        }
        const float blue[4]{0, 0, 1, 1};
        frame.commands->ClearRenderTargetView(frame.colorRtv, blue, 0, nullptr);
        if (active->cameraCase != CameraCase::Off) return active->RecordCamera(frame);
        return active->outlineCase == OutlineCase::FailedPreview ? MMS_E_FAILED : MMS_OK;
    }
    static bool HasPost(uint32_t mode) noexcept { return !active->clocks && (mode == 0 || active->exportPost); }
    static int32_t BeginExport(uint64_t generation, uint32_t mode, uint64_t) noexcept {
        return generation && mode && active->exportPost ? MMS_OK : MMS_E_NOT_READY;
    }
    static bool HasDeformer(uint32_t stage) noexcept {
        return (active->clocks || (active->outlineCase == OutlineCase::Off && active->lightingCase == LightingCase::Off)) &&
               stage == MMS_DEFORMER_STAGE_POST_SKIN;
    }

    void DrawLayer(const MmsDx12ViewportFrameV1& frame) {
        if (!targets) {
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            desc.NumDescriptors = 2 + static_cast<UINT>(lightingTextures.size());
            Hr(frame.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&targets)), "create layer targets");
        }
        auto rtv = targets->GetCPUDescriptorHandleForHeapStart();
        const auto step = frame.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        constexpr auto readable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const bool lighting = lightingCase != LightingCase::Off;
        const auto clear = [&](Buffer& out, DXGI_FORMAT format, const float* value) {
            if (!out) {
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                desc.Width = frame.width;
                desc.Height = frame.height;
                desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
                desc.Format = format;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                Hr(frame.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&out)), "allocate named layer texture");
                frame.device->CreateRenderTargetView(out.Get(), nullptr, rtv);
            } else if (lighting) {
                Transition(frame.commands, out.Get(), readable, D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
            frame.commands->ClearRenderTargetView(rtv, value, 0, nullptr);
            if (out.Get() == lightingTextures[0].Get() &&
                (lightingCase == LightingCase::SharedEdge || lightingCase == LightingCase::SeparateSurface)) {
                // The center ray hits the flat left face. One MSAA sample
                // belongs to the right face whose depth increases by .0005/px.
                const LONG x = static_cast<LONG>(frame.width / 2) + 1;
                const D3D12_RECT column{x, 0, x+1, static_cast<LONG>(frame.height)};
                const float neighbor[]{1.f, lightingCase == LightingCase::SharedEdge ? .2004f : .6f, 0.f, 1.f};
                frame.commands->ClearRenderTargetView(rtv, neighbor, 1, &column);
            }
            if (lighting) Transition(frame.commands, out.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, readable);
            rtv.ptr += step;
        };
        if (lighting) {
            // Match the non-composited data layers published by the path tracer.
            rtv.ptr += 2 * step;
            lightingLayers = {};
            lightingLayers.h = {sizeof(lightingLayers), 1, 0};
            const auto publish = [&](const char* name, const std::array<float, 4>& rgba) {
                const auto i = lightingLayers.count++;
                auto& layer = lightingLayers.layers[i];
                layer.h = {sizeof(layer), 1, 0};
                strcpy_s(layer.name, name);
                layer.colorFormat = i ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT;
                clear(lightingTextures[i], layer.colorFormat, rgba.data());
                layer.color = lightingTextures[i].Get();
                layer.colorState = readable;
                layer.width = frame.width;
                layer.height = frame.height;
                layer.blendMode = MMS_DX12_LAYER_BLEND_NONE;
                layer.flags = MMS_DX12_LAYER_FLAG_LINEAR_COLOR | (i ? MMS_DX12_LAYER_FLAG_HAS_ALPHA : 0u);
                layer.opacity = 1.f;
                layer.order = -static_cast<int32_t>(i);
            };
            const bool direct = lightingCase == LightingCase::Direct;
            publish("dxr.visibility", {1.f, lightingCase == LightingCase::WrongDepth ? .8f : .2f, 0.f,
                                       direct || lightingCase == LightingCase::ZeroStrength ? 0.f : 1.f});
            if (lightingCase != LightingCase::MissingIndirect)
                publish("dxr.indirect", {0.f, 0.f, 1.f, lightingCase == LightingCase::Uncovered ? 0.f : 1.f});
            if (direct) {
                publish("dxr.lights", {1.f, 0.f, 0.f, 1.f});
                publish("dxr.sun", {0.f, 0.f, 0.f, 1.f}); // Valid replacement with zero key intensity.
            }
            return;
        }
        const float blue[4]{0, 0, 1, 1}, z[4]{calls % 2 ? .1f : .95f};
        clear(color, DXGI_FORMAT_R8G8B8A8_UNORM, blue);
        clear(depth, DXGI_FORMAT_R32_FLOAT, z);
    }
    static int32_t QueryLayer(const char* name, MmsDx12FrameLayerV1& out) noexcept {
        MmsDx12FrameLayerListV1 layers{};
        if (QueryLayers(layers) == MMS_OK) {
            for (uint32_t i = 0; i < layers.count; ++i) {
                if (std::strcmp(layers.layers[i].name, name)) continue;
                out = layers.layers[i];
                return MMS_OK;
            }
        }
        return MMS_E_NOT_FOUND;
    }
    static int32_t QueryLayers(MmsDx12FrameLayerListV1& out) noexcept {
        auto& self = *active;
        if (self.lightingCase != LightingCase::Off) {
            if (!HasLayer()) return MMS_E_NOT_READY;
            out = self.lightingLayers;
            return MMS_OK;
        }
        if (HasViewport() || !self.color || !self.depth) return MMS_E_NOT_READY;
        out.h = {sizeof(out), 1, 0};
        out.count = 1;
        auto& layer = out.layers[0];
        layer.h = {sizeof(layer), 1, 0};
        strcpy_s(layer.name, self.outlineCase >= OutlineCase::Beauty ? "dxr.beauty" : "test.blue");
        layer.color = self.color.Get();
        layer.depth = self.depth.Get();
        layer.colorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        layer.depthFormat = DXGI_FORMAT_R32_FLOAT;
        layer.width = static_cast<UINT>(layer.color->GetDesc().Width);
        layer.height = layer.color->GetDesc().Height;
        layer.colorState = layer.depthState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        layer.blendMode = self.outlineCase == OutlineCase::Off
            ? MMS_DX12_LAYER_BLEND_DEPTH_COMPOSITE : MMS_DX12_LAYER_BLEND_NORMAL;
        layer.flags = MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE;
        layer.opacity = 1.f;
        if (self.outlineCase == OutlineCase::EarlierLayer || self.outlineCase == OutlineCase::LaterLayer) {
            out.count = 2;
            out.layers[1] = layer;
            strcpy_s(out.layers[1].name, "test.blue");
            layer.opacity = .5f;
            if (self.outlineCase == OutlineCase::EarlierLayer) std::swap(layer, out.layers[1]);
        }
        ++self.queries;
        return MMS_OK;
    }

    static void Allocate(ID3D12Device* device, Buffer& out, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        if (out) return;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = type == D3D12_HEAP_TYPE_UPLOAD ? 2 * sizeof(float) : pixelOffset + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Hr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
            IID_PPV_ARGS(&out)), "allocate layer probe buffer");
    }
    static void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                           D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &barrier);
    }
    uint32_t TotalIndices() const { return modelIndices + (second ? second->indexCount : 0) + accessoryElements; }

    static void CheckConstants(const MmsDx12DeformerFrameV1& frame) {
        constexpr char key[] = MMS_DX12_DEFORMER_DATA_CONSTANTS;
        const MmsString id{key, sizeof(key) - 1};
        using Slice = MmsDx12DeformerConstantsV1;
        const auto read = [&](Slice& request, uint32_t size = sizeof(Slice)) {
            return frame.queryData(frame.dataContext, id, &request, size);
        };
        Check(frame.queryData && frame.queryData(frame.dataContext, id, nullptr, 0) == MMS_OK &&
              frame.queryData(frame.dataContext, id, nullptr, sizeof(Slice)) == MMS_E_ARGUMENT,
              "only a zero-length null query probes constant support");
        const auto reject = [&](Slice request, MmsResult status, uint32_t size = sizeof(Slice)) {
            request.cpu = &request;
            request.gpu = 1234;
            const auto before = request;
            Check(read(request, size) == status && !std::memcmp(&request, &before, sizeof(request)),
                  "invalid constant query leaves all fields intact");
        };
        reject({{sizeof(Slice), 1, 0}, 1}, MMS_E_ARGUMENT, sizeof(Slice) - 1);
        reject({{sizeof(Slice), 1, 1}, 1}, MMS_E_VERSION);
        reject({{sizeof(Slice), 1, 0}, 1, 1}, MMS_E_ARGUMENT);
        reject({{sizeof(Slice), 1, 0}, 0}, MMS_E_ARGUMENT);
        reject({{sizeof(Slice), 1, 0}, MMS_DX12_DEFORMER_CONSTANT_BYTES + 1}, MMS_E_ARGUMENT);

        // Force a new page. Earlier reservations must remain writable.
        std::array<Slice, 10> slices{};
        for (size_t i = 0; i < slices.size(); ++i) {
            auto& s = slices[i];
            const auto bytes = i ? MMS_DX12_DEFORMER_CONSTANT_BYTES : 1u;
            s = {{sizeof(s), 1, 0}, bytes};
            Check(read(s) == MMS_OK && s.cpu && s.gpu && s.bytes == bytes &&
                  !((reinterpret_cast<uintptr_t>(s.cpu) | s.gpu) & 255), "aligned frame constants");
            for (size_t j = 0; j < i; ++j) {
                const auto& a = slices[j];
                const auto first = reinterpret_cast<uintptr_t>(a.cpu), next = reinterpret_cast<uintptr_t>(s.cpu);
                Check((a.gpu + a.bytes <= s.gpu || s.gpu + s.bytes <= a.gpu) &&
                      (first + a.bytes <= next || next + s.bytes <= first), "live constants do not overlap");
            }
        }
        for (auto& s : slices) std::memset(s.cpu, 0x5a, s.bytes);
    }

    uint64_t firstTopology = 0;
    void CheckMaterials(const MmsDx12DeformerFrameV1& frame) {
        constexpr char key[] = MMS_DX12_DEFORMER_DATA_MATERIALS;
        const MmsString id{key, sizeof(key) - 1};
        Check(frame.queryData && frame.queryData(frame.dataContext, id, nullptr, 0) == MMS_OK,
              "post-skin callback supports material queries");
        const auto read = [&](uint32_t index) {
            MmsDx12DeformerMaterialsV1 view{{sizeof(view), 1, 0}, index};
            Check(frame.queryData(frame.dataContext, id, &view, sizeof(view)) == MMS_OK &&
                  view.h.size == sizeof(view) && view.h.major == 1 && !view.h.minor &&
                  view.rangeIndex == index && view.materials && view.indices && view.topologyRevision,
                  "borrow material ranges and authored indices by deformer range number");
            return view;
        };
        const auto first = read(0);
        if (deforms == 28 || second)
            Check(firstTopology == first.topologyRevision, "unrelated accessory or model indices preserve first topology");
        firstTopology = first.topologyRevision;
        if (!deforms) {
            const auto reject = [&](MmsString name, MmsDx12DeformerMaterialsV1 value, uint32_t size, MmsResult expected) {
                const auto before = value;
                const auto result = frame.queryData(frame.dataContext, name, &value, size);
                Check(result == expected && !std::memcmp(&value, &before, sizeof(value)),
                      "invalid material query preserves caller output");
            };
            auto bad = first;
            ++bad.h.minor;
            reject(id, bad, sizeof(bad), MMS_E_VERSION);
            bad = first;
            bad.rangeIndex = frame.rangeCount;
            reject(id, bad, sizeof(bad), MMS_E_ARGUMENT);
            reject(id, first, sizeof(first) - 1, MMS_E_ARGUMENT);
            reject(id, first, 0, MMS_E_ARGUMENT);
            Check(frame.queryData(frame.dataContext, id, nullptr, sizeof(first)) == MMS_E_ARGUMENT,
                  "sized query requires output storage");
            reject({key, id.bytes - 1}, first, sizeof(first), MMS_E_UNSUPPORTED);
            constexpr char suffix[] = MMS_DX12_DEFORMER_DATA_MATERIALS "\0x";
            reject({suffix, sizeof(suffix) - 1}, first, sizeof(first), MMS_E_ARGUMENT);
        }
        Check(frame.indexCount - accessoryElements <= authored.size(), "bound borrowed index copies");
        if (second) {
            const auto& range = frame.ranges[1];
            Check(range.modelSlot == 5 && range.vertexOffset == 12 && range.vertexCount == 12 &&
                  range.indexOffset == modelIndices && range.indexCount == second->indexCount,
                  "second model occupies nonzero vertex and index bases");
            const auto extra = read(1);
            const auto* materials = static_cast<const mdl::ModelMaterialRecord*>(second->materials);
            Check(extra.materialCount == second->materialCount, "empty materials retain their source ordinal");
            unsigned offset = range.indexOffset;
            for (unsigned i = 0; i < extra.materialCount; ++i) {
                const auto& part = extra.materials[i];
                Check(part.indexOffset == offset && part.indexCount == unsigned(materials[i].faceVertexCount),
                      "material spans follow original counts and absolute index offsets");
                offset += part.indexCount;
            }
            Check(offset == frame.indexCount - accessoryElements, "model material ranges exclude the accessory");
            std::copy_n(extra.indices + range.indexOffset, range.indexCount, authored.begin() + range.indexOffset);
            secondTopology = extra.topologyRevision;
        }
        // A query for another range must not invalidate this callback's first view.
        const auto again = read(0);
        Check(again.topologyRevision == first.topologyRevision && first.materialCount == 1 &&
              first.materials[0].indexOffset == 0 && first.materials[0].indexCount == modelIndices,
              "repeated material queries preserve the first model's span and revision");
        std::copy_n(first.indices, modelIndices, authored.begin());
    }

    D3D12_GPU_VIRTUAL_ADDRESS bindAddress = 0;
    void CheckSkinning(const MmsDx12DeformerFrameV1& frame) {
        constexpr char key[] = MMS_DX12_DEFORMER_DATA_SKINNING;
        const MmsString id{key, sizeof(key) - 1};
        Check(frame.queryData && frame.queryData(frame.dataContext, id, nullptr, 0) == MMS_OK,
              "post-skin callback supports querying GPU skin inputs");
        const auto read = [&](uint32_t index, uint32_t flags) {
            MmsDx12DeformerSkinningV1 view{{sizeof(view), 1, 0}, index, flags};
            Check(frame.queryData(frame.dataContext, id, &view, sizeof(view)) == MMS_OK &&
                  view.h.size == sizeof(view) && view.h.major == 1 && !view.h.minor &&
                  view.rangeIndex == index && view.flags == flags && !view.reserved,
                  "borrow the current skin ticket by deformer range");
            Check(view.vertices && view.bones && view.vertices != frame.vertexBuffer &&
                  view.vertexStride == sizeof(MmsDx12SkinVertexV1) && view.boneStride == sizeof(MmsDx12SkinBoneV1) &&
                  view.vertexState == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE &&
                  view.boneState == D3D12_RESOURCE_STATE_GENERIC_READ,
                  "current vertex and bone streams have the published layout and SRV states");
            Check(flags ? view.bindVertices && view.bindVertexState == D3D12_RESOURCE_STATE_GENERIC_READ
                        : !view.bindVertices, "only explicit bind queries return a model-local stream");
            return view;
        };
        const auto first = read(0, 0);
        Check(first.boneOffset == 0 && first.boneCount == 1 && first.materialOffset == 0 &&
              first.materialCount == 1, "first model starts at the head of each packed table");
        if (!deforms) {
            const auto reject = [&](MmsString name, MmsDx12DeformerSkinningV1 view, uint32_t bytes, MmsResult expected) {
                const auto before = view;
                Check(frame.queryData(frame.dataContext, name, &view, bytes) == expected &&
                      !std::memcmp(&view, &before, sizeof(view)), "failed skin lookup preserves the entire output");
            };
            auto bad = first;
            ++bad.h.minor;
            reject(id, bad, sizeof(bad), MMS_E_VERSION);
            bad = first;
            bad.rangeIndex = frame.rangeCount;
            reject(id, bad, sizeof(bad), MMS_E_ARGUMENT);
            bad = first;
            bad.flags = UINT32_MAX;
            reject(id, bad, sizeof(bad), MMS_E_ARGUMENT);
            reject(id, first, sizeof(first) - 1, MMS_E_ARGUMENT);
            reject(id, first, 0, MMS_E_ARGUMENT);
            Check(frame.queryData(frame.dataContext, id, nullptr, sizeof(first)) == MMS_E_ARGUMENT,
                  "sized skin query requires output storage");
            reject({key, id.bytes - 1}, first, sizeof(first), MMS_E_UNSUPPORTED);
            constexpr char suffix[] = MMS_DX12_DEFORMER_DATA_SKINNING "\0x";
            reject({suffix, sizeof(suffix) - 1}, first, sizeof(first), MMS_E_ARGUMENT);
        }
        const auto view = read(second ? 1 : 0, MMS_DX12_SKIN_BIND_VERTICES);
        const auto& range = frame.ranges[view.rangeIndex];
        Check(view.vertices == first.vertices && view.bones == first.bones &&
              view.boneOffset == (second ? 1u : 0u) && view.boneCount == (second ? 2u : 1u) &&
              view.materialOffset == (second ? 1u : 0u) && view.materialCount == (second ? 3u : 1u),
              "second model shares the current streams and exposes its absolute bone and material bases");
        const auto again = read(view.rangeIndex, MMS_DX12_SKIN_BIND_VERTICES);
        Check(again.bindVertices == view.bindVertices, "repeated queries share the same immutable bind buffer");
        if (second) bindAddress = view.bindVertices->GetGPUVirtualAddress();
        Check(view.vertices->GetDesc().Width >= UINT64(range.vertexOffset + range.vertexCount) * view.vertexStride &&
              view.bindVertices->GetDesc().Width >= UINT64(range.vertexCount) * view.vertexStride &&
              view.bones->GetDesc().Width >= UINT64(view.boneOffset + view.boneCount) * view.boneStride,
              "skin input slices fit their resources");

        // Inspect vertex zero of the selected model, and its last bone. Upload
        // heaps already allow COPY_SOURCE. Restore the DEFAULT input for draws.
        Allocate(frame.device, readback, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        Transition(frame.commands, view.vertices, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        frame.commands->CopyBufferRegion(readback.Get(), offsetof(Result, live), view.vertices,
                                         UINT64(range.vertexOffset) * view.vertexStride, sizeof(Result::live));
        Transition(frame.commands, view.vertices, D3D12_RESOURCE_STATE_COPY_SOURCE,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        frame.commands->CopyBufferRegion(readback.Get(), offsetof(Result, bind), view.bindVertices, 0, sizeof(Result::bind));
        frame.commands->CopyBufferRegion(readback.Get(), offsetof(Result, bone), view.bones,
            UINT64(view.boneOffset + view.boneCount - 1) * view.boneStride, sizeof(Result::bone));
        Transition(frame.commands, frame.vertexBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        frame.commands->CopyBufferRegion(readback.Get(), offsetof(Result, skinnedX), frame.vertexBuffer,
                                         UINT64(range.vertexOffset) * frame.vertexStride, sizeof(float));
        Transition(frame.commands, frame.vertexBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }

    static int32_t Deform(uint32_t, const MmsDx12DeformerFrameV1& frame) noexcept {
        auto& self = *active;
        if (self.clocks) {
            self.clocks->deformer.Read(frame.timelineFrame, frame.timeSeconds);
            self.clocks->flags = frame.flags;
            self.clocks->serial = frame.frameSerial;
            self.clocks->generation = frame.deviceGeneration;
            self.clocks->delta = frame.deltaSeconds;
            return MMS_OK;
        }
        try {
            Check(frame.vertexCount == (self.second ? 24u : 12u) + self.accessoryElements &&
                  frame.indexCount == self.TotalIndices() &&
                  frame.rangeCount == (self.second ? 2u : 1u) && frame.ranges,
                  "model ranges exclude the three-vertex accessory");
            const auto& range = frame.ranges[0];
            self.modelObject = range.object;
            Check(range.modelSlot == self.modelSlot && range.vertexOffset == 0 && range.vertexCount == 12 &&
                  range.indexOffset == 0 && range.indexCount == self.modelIndices,
                  "post-skin deformation excludes accessory vertices and indices");
            if (!self.deforms) CheckConstants(frame);
            constexpr char key[] = MMS_DX12_FRAME_DATA_RAYTRACING;
            const MmsString id{key, sizeof(key) - 1};
            MmsDx12FrameRaytracingDataV1 rt{{sizeof(rt), 1, 0}};
            rt.flags = MMS_DX12_FRAME_RT_TLAS;
            rt.tlasGpuAddress = 1;
            rt.instanceCount = 1;
            Check(frame.queryData(frame.dataContext, id, nullptr, 0) == MMS_OK &&
                  frame.queryData(frame.dataContext, id, &rt, sizeof(rt)) == MMS_OK &&
                  bool(rt.flags & MMS_DX12_FRAME_RT_INLINE) == (rt.raytracingTier >= D3D12_RAYTRACING_TIER_1_1) &&
                  !(rt.flags & MMS_DX12_FRAME_RT_TLAS) && !rt.tlas && !rt.tlasGpuAddress && !rt.instanceCount,
                  "post-skin reports raytracing capability without building from unfinished geometry");
            self.CheckMaterials(frame);
            self.CheckSkinning(frame);
            // Vertex zero is not referenced by either model triangle.
            Allocate(frame.device, self.upload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            void* data = nullptr;
            D3D12_RANGE empty{};
            Hr(self.upload->Map(0, &empty, &data), "map deformer marker");
            const float values[] = {float(++self.deforms), self.movingDepth};
            std::memcpy(data, values, sizeof(values));
            self.upload->Unmap(0, nullptr);
            Transition(frame.commands, frame.vertexBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
            frame.commands->CopyBufferRegion(frame.vertexBuffer, 0, self.upload.Get(), 0, sizeof(float));
            if (self.movingDepth > 0) {
                for (const auto vertex : self.movingFace)
                    frame.commands->CopyBufferRegion(frame.vertexBuffer, vertex * frame.vertexStride + 2 * sizeof(float),
                                                     self.upload.Get(), sizeof(float), sizeof(float));
                constexpr auto state = D3D12_RESOURCE_STATE_INDEX_BUFFER | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                Transition(frame.commands, frame.indexBuffer, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                frame.commands->CopyBufferRegion(self.readback.Get(), offsetof(Result, beforeSort), frame.indexBuffer,
                                                 0, sizeof(Result::beforeSort));
                Transition(frame.commands, frame.indexBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
            }
            Transition(frame.commands, frame.vertexBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            return self.failAfterWrite ? MMS_E_FAILED : MMS_OK;
        } catch (const std::exception& e) { self.error = e.what(); return MMS_E_FAILED; }
    }
    // Exercise slot reuse both before and during the post-skin depth reversal.
    static bool ProbeCameraQuota(unsigned frame) {
        return (frame >= 1 && frame <= 6) || (frame >= 33 && frame <= 38);
    }
    void RecordCameraQuota(const MmsDx12ViewportFrameV1& source, const plugins::Dx12PostprocessCommandSink& sink) {
        Check(source.recordSceneView && source.offscreen, "layer has a same-frame camera recorder");
        Allocate(source.device, cameraReadback, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        MmsDx12SceneViewV1 request{{sizeof(request), 1, 0}};
        request.width = request.height = 8;
        request.samples = 1;
        request.clearColor[3] = 1.f;
        for (unsigned i : {0u, 5u, 10u, 15u}) request.view[i] = request.projection[i] = 1.f;
        const MmsDx12SceneViewExcludeV1 hidden[]{{MMS_DX12_OBJECT_MODEL, modelSlot}, {MMS_DX12_OBJECT_ACCESSORY, 0}};
        request.exclude = hidden;
        request.excludeCount = 2;
        const auto producer = [&](unsigned channel, unsigned count, bool accept, UINT offset) {
            auto* list = sink.begin(sink.context);
            Check(list != nullptr, "begin distinct layer list for camera quota");
            try {
                MmsDx12FrameLayerV1 image{{sizeof(image), 1, 0}};
                const auto record = [&] { return source.recordSceneView(source.offscreen, &request, &image); };
                request.clearColor[channel] = 1.f;
                for (unsigned i = 0; i < count; ++i)
                    Check(record() == MMS_OK && image.color, "discarded layer must return its camera quota");
                request.clearColor[channel] = 0.f;
                if (count == MMS_DX12_SCENE_VIEW_MAX - 1) {
                    const auto before = image;
                    Check(record() == MMS_E_MEMORY && !std::memcmp(&image, &before, sizeof(image)),
                          "17th camera is rejected without changing the last image");
                }
                D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
                src.pResource = image.color;
                src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                dst.pResource = cameraReadback.Get();
                dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                dst.PlacedFootprint = {offset, {image.colorFormat, 1, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT}};
                const D3D12_BOX box{0, 0, 0, 1, 1, 1};
                Transition(list, image.color, image.colorState, D3D12_RESOURCE_STATE_COPY_SOURCE);
                list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
                Transition(list, image.color, D3D12_RESOURCE_STATE_COPY_SOURCE, image.colorState);
            } catch (...) {
                sink.finish(sink.context, false);
                throw;
            }
            Check(sink.finish(sink.context, accept) == accept, "camera layer submission outcome");
        };
        // The rejected red list would overwrite blue. Only its quota should
        // become available to the next producer, preserving the blue target.
        producer(2, 1, true, 0);
        producer(0, MMS_DX12_SCENE_VIEW_MAX - 1, false, 0);
        producer(1, MMS_DX12_SCENE_VIEW_MAX - 1, true, alignment);
    }
    static int32_t Record(const MmsDx12ViewportFrameV1& source, const MmsDx12EffectClocksV1&,
                          const MmsSpan&, const MmsSpan&, const MmsDx12VideoSampleInfoV1*, uint64_t radianceRevision,
                          const plugins::Dx12PostprocessCommandSink& sink) noexcept {
        if (active->clocks) {
            active->clocks->layer.Read(source.timelineFrame, source.timelineSeconds);
            return MMS_E_NOT_FOUND; // Observe the early callback without publishing a layer.
        }
        auto frame = source;
        MmsDx12FrameTemporalDataV1 temporal{{sizeof(temporal), 1, 0}};
        if (!frame.queryData || frame.queryData(frame.frameDataContext, MMS_DX12_FRAME_DATA_TEMPORAL,
                &temporal, sizeof(temporal)) != MMS_OK)
            active->error = "early layer temporal query failed";
        else if ((temporal.flags & MMS_DX12_FRAME_TEMPORAL_MOTION_VECTORS) || temporal.motionVectors)
            active->error = "early layer cannot read motion before rasterization";
        frame.commands = sink.begin(sink.context);
        if (!frame.commands) return MMS_E_FAILED;
        const auto result = RecordLayer(frame, radianceRevision);
        if (!sink.finish(sink.context, result == MMS_OK)) return MMS_E_FAILED;
        if (HasDeformer(MMS_DEFORMER_STAGE_POST_SKIN)) {
            // A rejected second list would overwrite the accepted marker checked by Verify.
            auto* rejected = sink.begin(sink.context);
            if (!rejected) return MMS_E_FAILED;
            rejected->CopyBufferRegion(active->readback.Get(), offsetof(Result, marker),
                                       active->upload.Get(), sizeof(float), sizeof(float));
            if (sink.finish(sink.context, false) || rejected == frame.commands)
                active->error = "layer command lists were not isolated";
            if (ProbeCameraQuota(active->calls)) {
                try { active->RecordCameraQuota(source, sink); }
                catch (const std::exception& e) { active->error = e.what(); return MMS_E_FAILED; }
            }
        }
        return MMS_OK;
    }
    template<class T> struct FixtureEdit {
        T& field;
        T original;
        FixtureEdit(T& target, T value) : field(target), original(target) { field = value; }
        ~FixtureEdit() { field = original; }
    };

    void CheckFrozenEnvironment(const MmsDx12ViewportFrameV1& frame) {
        const auto read = [&](const char* key, auto& data) {
            data.h = {sizeof(data), 1, 0};
            Check(frame.queryData && frame.queryData(frame.frameDataContext, key, &data, sizeof(data)) == MMS_OK,
                  "read the layer's gravity and shadow settings");
        };
        MmsDx12FrameGravityDataV1 gravity{}, afterGravity{};
        MmsDx12FrameShadowDataV1 shadow{}, afterShadow{};
        read(MMS_DX12_FRAME_DATA_GRAVITY, gravity);
        read(MMS_DX12_FRAME_DATA_SHADOW, shadow);
        Check((gravity.flags & MMS_DX12_FRAME_GRAVITY_SETTINGS) && gravity.magnitude == fixture.GravityMagnitude() &&
              std::equal(gravity.direction, gravity.direction + 3, fixture.GravityDirection()) &&
              gravity.noise == fixture.GravityNoise() && bool(gravity.noiseEnabled) == bool(fixture.GravityNoiseEnabled()),
              "gravity matches the original fixture");
        Check(bool(shadow.flags & MMS_DX12_FRAME_SHADOW_GROUND) == bool(fixture.GroundShadowEnabled()) &&
              (!fixture.GroundShadowEnabled() || shadow.groundShadowColor[3] == fixture.ProjectedShadowDiffuseAlpha()),
              "ground shadow matches the original fixture");

        const FixtureEdit<float> direction(fixture.GravityX(), fixture.GravityX() + 1.f);
        const FixtureEdit<float> magnitude(fixture.GravityMagnitude(), fixture.GravityMagnitude() + 3.f);
        const FixtureEdit<int32_t> noise(fixture.GravityNoise(), fixture.GravityNoise() ^ 1);
        const FixtureEdit<uint8_t> wind(fixture.GravityNoiseEnabled(), !fixture.GravityNoiseEnabled());
        const FixtureEdit<uint8_t> ground(fixture.GroundShadowEnabled(), !fixture.GroundShadowEnabled());
        const FixtureEdit<float> alpha(fixture.ProjectedShadowDiffuseAlpha(), fixture.ProjectedShadowDiffuseAlpha() + .25f);
        read(MMS_DX12_FRAME_DATA_GRAVITY, afterGravity);
        read(MMS_DX12_FRAME_DATA_SHADOW, afterShadow);
        Check(afterGravity.flags == gravity.flags && afterGravity.magnitude == gravity.magnitude &&
              afterGravity.noise == gravity.noise && afterGravity.noiseEnabled == gravity.noiseEnabled &&
              std::equal(gravity.direction, gravity.direction + 3, afterGravity.direction) &&
              std::equal(gravity.gravity, gravity.gravity + 3, afterGravity.gravity),
              "gravity settings and acceleration survive live edits during a layer callback");
        Check(afterShadow.flags == shadow.flags &&
              std::equal(shadow.groundShadowColor, shadow.groundShadowColor + 4, afterShadow.groundShadowColor),
              "ground shadow and color survive live edits during a layer callback");
    }

    void CheckFrozenObjects(const MmsDx12ViewportFrameV1& frame) {
        CheckFrozenEnvironment(frame);
        auto* raw = fixture.ModelSlot(modelSlot);
        auto* accessory = fixture.AccessorySlot(0);
        Check(raw && accessory && frame.readObject && frame.objects && frame.projectPath,
              "the layer receives the fixture's evaluated scene");
        auto& model = *mdl::Mdl(raw);
        Check(model.boneCount && model.boneTable, "the fixture has a root bone");
        auto& root = model.boneTable[0];
        auto& ambient = fixture.SceneLight().Ambient.r;
        const std::wstring projectPath = fixture.EnvFileName(), modelPath = model.path, propPath = accessory->sourcePath;

        // Change the owned inputs before the first query. Unwind every edit
        // before recording any more commands, including on assertion failure.
        const FixtureEdit<wchar_t> project(fixture.EnvFileName()[0], L'P');
        const FixtureEdit<wchar_t> source(model.path[0], L'M');
        const FixtureEdit<wchar_t> prop(accessory->sourcePath[0], L'A');
        const FixtureEdit<float> boneX(root.matInit[12], root.matInit[12] + 7.f);
        const FixtureEdit<float> accessoryX(accessory->position[0], accessory->position[0] - 3.f);
        const FixtureEdit<float> red(ambient, ambient * .5f);
        const auto path = [&](uint32_t kind, uint32_t slot) {
            const auto* end = frame.objects + frame.objectCount;
            const auto* item = std::find_if(frame.objects, end, [&](const auto& object) {
                return object.kind == kind && object.slot == slot;
            });
            Check(item != end && item->sourcePath, "the frame owns the requested object path");
            return item->sourcePath;
        };
        Check(projectPath == frame.projectPath && modelPath == path(MMS_DX12_OBJECT_MODEL, modelSlot) &&
              propPath == path(MMS_DX12_OBJECT_ACCESSORY, 0), "layer paths survive edits to the source buffers");
        const auto read = [&](uint32_t kind, uint32_t slot, const wchar_t* name, int bone) {
            MmsDx12ObjectValueV1 value{{sizeof(value), 1, 0}};
            Check(frame.readObject(frame.offscreen, kind, slot, name, bone, &value) == MMS_OK,
                  "read the captured layer object");
            return value;
        };
        const auto pose = read(MMS_DX12_OBJECT_MODEL, modelSlot, nullptr, 0);
        Check((pose.flags & MMS_DX12_OBJECT_MATRIX) && pose.values[12] == boneX.original,
              "layer bone lookup preserves the evaluated root transform");
        const auto placement = read(MMS_DX12_OBJECT_ACCESSORY, 0, nullptr, -1);
        Check((placement.flags & MMS_DX12_OBJECT_MATRIX) && placement.values[12] == accessoryX.original &&
              read(MMS_DX12_OBJECT_ACCESSORY, 0, L"X", -1).values[12] == accessoryX.original,
              "layer accessory matrix and channel share the captured position");
        Check(frame.lightColor[0] == red.original &&
              read(MMS_DX12_OBJECT_LIGHT, 0, L"Ambient", -1).values[0] == red.original,
              "layer lighting and object lookup share the captured ambient color");
    }

    static int32_t RecordLayer(const MmsDx12ViewportFrameV1& frame, uint64_t radianceRevision) noexcept {
        auto& self = *active;
        try {
            if (self.outlineCase != OutlineCase::Off || self.lightingCase != LightingCase::Off) {
                self.DrawLayer(frame);
                return MMS_OK;
            }
            Check(frame.sceneRevision && radianceRevision && frame.requestNextFrame && frame.vertices && frame.indices && frame.slot < 3,
                  "layer-only viewport receives live geometry and an accumulable revision");
            if (self.calls < 2) {
                MmsDx12FrameRaytracingDataV1 rt{{sizeof(rt), 1, 0}};
                Check(frame.queryData && frame.queryData(frame.frameDataContext, MMS_DX12_FRAME_DATA_RAYTRACING,
                      &rt, sizeof(rt)) == MMS_OK, "layer can query raytracing after the last deformer");
                if (rt.raytracingTier >= D3D12_RAYTRACING_TIER_1_1)
                    Check((rt.flags & MMS_DX12_FRAME_RT_TLAS) && rt.tlas && rt.instanceCount &&
                          rt.tlasGpuAddress && rt.tlasGpuAddress == rt.tlas->GetGPUVirtualAddress(),
                          "layer can build a TLAS from the finished frame");
                if (self.calls == 1)
                    std::printf("Layer raytracing tier=%u instances=%u\n", rt.raytracingTier, rt.instanceCount);
            }
            if (!self.calls) {
                self.CheckFrozenObjects(frame);
                frame.device->QueryInterface(IID_PPV_ARGS(&self.messages));
                MmsDx12ObjectValueV1 object{{sizeof(object), 1, 0}};
                Check(frame.readObject && frame.objectCount && frame.objects &&
                      frame.readObject(frame.offscreen, frame.objects[0].kind, frame.objects[0].slot,
                                       nullptr, -1, &object) == MMS_OK,
                      "layer can resolve its live object data before the main draw");
                Check(frame.queryData && frame.queryData(frame.frameDataContext, MMS_DX12_DEFORMER_DATA_MATERIALS,
                      nullptr, 0) == MMS_E_UNSUPPORTED, "viewport callback does not expose post-skin material data");
                Check(frame.queryData(frame.frameDataContext, MMS_DX12_DEFORMER_DATA_SKINNING, nullptr, 0) == MMS_E_UNSUPPORTED,
                      "viewport callback does not expose post-skin inputs");
                Check(frame.queryData(frame.frameDataContext, MMS_DX12_DEFORMER_DATA_CONSTANTS, nullptr, 0) == MMS_E_UNSUPPORTED,
                      "viewport cannot allocate post-skin constants");
            }
            MmsDx12FrameTextureStateV1 textures{{sizeof(textures), 1, 0}};
            Check(frame.queryData && frame.queryData(frame.frameDataContext, MMS_DX12_FRAME_DATA_TEXTURES,
                  &textures, sizeof(textures)) == MMS_OK && textures.textureCacheRevision,
                  "layer receives a valid texture cache revision");
            self.textureRevision = textures.textureCacheRevision;
            ++self.calls;
            self.slots |= 1u << frame.slot;
            if (self.revision != frame.sceneRevision) self.samples = 0;
            self.revision = frame.sceneRevision;
            self.surfaceRevision = radianceRevision;
            *frame.requestNextFrame = ++self.samples < 3;
            Allocate(frame.device, self.readback, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            const auto copy = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES state, UINT offset, UINT bytes) {
                Transition(frame.commands, resource, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                frame.commands->CopyBufferRegion(self.readback.Get(), offset, resource, 0, bytes);
                Transition(frame.commands, resource, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
            };
            Check(frame.indexCount == self.TotalIndices() && frame.indexCount <= std::size(Result{}.indices),
                  "bounded index readback");
            copy(frame.indices, D3D12_RESOURCE_STATE_INDEX_BUFFER | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                 0, frame.indexCount * 4);
            copy(frame.vertices, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, offsetof(Result, marker), 4);
            self.DrawLayer(frame);
            return MMS_OK;
        } catch (const std::exception& e) { self.error = e.what(); return MMS_E_FAILED; }
    }
    // Sample the compositor output before the editor draws its HUD.
    static MmsResult ReadComposite(MmsDx12PostprocessFrameV1 frame,
                                   const plugins::Dx12PostprocessCommandSink& sink) noexcept {
        if (!active->readback) return MMS_E_NOT_READY;
        const bool retry = active->lightingCase == LightingCase::Baseline ||
                           active->outlineCase == OutlineCase::FailedPreview;
        const auto query = [&] {
            constexpr char key[] = MMS_DX12_FRAME_DATA_RAYTRACING;
            MmsDx12FrameRaytracingDataV1 rt{{sizeof(rt), 1, 0}};
            return frame.queryData && frame.queryData(frame.frameDataContext, {key, sizeof(key) - 1},
                &rt, sizeof(rt)) == MMS_OK && (rt.raytracingTier < D3D12_RAYTRACING_TIER_1_1 ||
                ((rt.flags & MMS_DX12_FRAME_RT_TLAS) && rt.tlas && rt.tlasGpuAddress && rt.instanceCount));
        };
        if (retry) {
            if (!sink.begin(sink.context)) return MMS_E_FAILED;
            const bool ready = query();
            if (sink.finish(sink.context, false) || !ready)
                active->error = "discard a postprocess list containing a raytracing query";
        }
        auto* commands = sink.begin(sink.context);
        if (!commands) return MMS_E_FAILED;
        if (active->observeTemporal) {
            constexpr char key[] = MMS_DX12_FRAME_DATA_TEMPORAL;
            MmsDx12FrameTemporalDataV1 data{{sizeof(data), 1, 0}};
            if (!frame.queryData || frame.queryData(frame.frameDataContext, {key, sizeof(key) - 1},
                    &data, sizeof(data)) != MMS_OK)
                active->error = "postprocess temporal query failed";
            active->previewGeneration = frame.deviceGeneration;
            active->temporalFlags = data.flags;
            active->previousViewX = data.previousView[12];
            active->previousJitterX = data.previousJitterOffset[0];
            active->jitterX = data.jitterOffset[0];
        }
        if (retry && !query()) active->error = "retry raytracing after discarded command lists";
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = frame.color;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = active->readback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = {pixelOffset, {frame.colorFormat, 1, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT}};
        const UINT x = frame.width / 2, y = frame.height / 2;
        const D3D12_BOX box{x, y, 0, x + 1, y + 1, 1};
        Transition(commands, frame.color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        commands->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
        Transition(commands, frame.color, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        ++active->composites;
        return sink.finish(sink.context, true) ? MMS_OK : MMS_E_FAILED;
    }
    DWORD CompositePixel(Host& host) {
        const auto previous = composites;
        const bool presented = RenderD3D12Native(host.app.get(), host.World()) && WaitD3D12Native();
        if (!error.empty()) throw std::runtime_error(error);
        if (!presented) throw std::runtime_error(D3D12NativeStatus());
        Check(composites == previous + 1, "read a new native composite");
        void* data = nullptr;
        Hr(readback->Map(0, nullptr, &data), "map the final composite pixel");
        DWORD pixel{};
        std::memcpy(&pixel, static_cast<const char*>(data) + pixelOffset, sizeof(pixel));
        D3D12_RANGE empty{0, 0};
        readback->Unmap(0, &empty);
        return pixel & 0xffffff;
    }
    void CheckNativeLighting(Host& host, Geometry& geometry) {
        // The identity projection puts the front face at depth .2. Leave the
        // gray surface unassigned so only the stock material can receive GI.
        auto& material = geometry.materials[0];
        const auto saved = material;
        std::fill_n(material.diffuse, 3, .35f);
        std::fill_n(material.diffuseMirror, 3, .35f);
        std::fill_n(material.ambient, 3, 0.f);
        material.diffuse[3] = 1.f;
        auto& aa = host.app->antialiasing;
        const auto savedAa = aa;
        const auto draw = [&](LightingCase test) {
            lightingCase = test;
            return CompositePixel(host);
        };
        for (bool multisample : {false, true}) {
            aa.enabled = multisample;
            aa.algorithm = antialias::Algorithm::Msaa4;
            const auto original = draw(LightingCase::Baseline);
            const auto blue = draw(LightingCase::Indirect);
            Check((original & 255) > 0 && (blue & 255) > (original & 255) + 8 &&
                  (blue & 255) > (blue >> 16) + 8, "native material receives blue indirect light");
            for (auto test : {LightingCase::MissingIndirect, LightingCase::ZeroStrength,
                              LightingCase::Uncovered, LightingCase::WrongDepth})
                Check(draw(test) == original, "missing, disabled or mismatched GI preserves native shading");
            const auto red = draw(LightingCase::Direct);
            Check((red >> 16) > (red & 255) + 8 && (red & 255) + 8 < (original & 255),
                  "native material receives red scene light with key and indirect lighting disabled");
            Check(draw(LightingCase::Baseline) == original, "disabling lighting clears previous layer bindings");
            if (multisample) {
                const auto savedVertices = geometry.vertices;
                const auto savedIndices = geometry.indices;
                const auto savedCount = geometry.record->indexCount;
                geometry.Set(true, false);
                // A shared vertical edge 0.2 pixels to the right of the ray.
                const auto w = lightingLayers.layers[0].width;
                const float edge = 2.f * (float(w / 2) + .2f) / w - 1.f;
                const auto place = [&](unsigned id, float x, float y, float z) {
                    auto* p = geometry.vertices[id].position;
                    p[0] = x; p[1] = y; p[2] = z;
                };
                place(9, -.8f, 0, .2f);
                place(2, edge, .8f, .2f);
                place(7, edge, -.8f, .2f);
                place(3, .8f, 0, .2f + (.8f - edge) * w * .00025f);
                geometry.indices[6] = 2;
                geometry.indices[10] = 7;
                plugins::InvalidateSceneBind(geometry.record.get(), MMS_CHANNEL_MESH);
                const auto joined = draw(LightingCase::SharedEdge);
                const auto separate = draw(LightingCase::SeparateSurface);
                std::printf("native MSAA edge reference=%06lx joined=%06lx separated=%06lx\n", blue, joined, separate);
                Check(joined == blue, "both sides of a shared MSAA edge receive the full indirect light");
                Check((separate & 255) + 5 < (blue & 255), "a different depth must not fill unmatched samples");
                geometry.vertices = savedVertices;
                geometry.indices = savedIndices;
                geometry.record->indexCount = material.faceVertexCount = savedCount;
                plugins::InvalidateSceneBind(geometry.record.get(), MMS_CHANNEL_MESH);
            }
        }
        lightingCase = LightingCase::Off;
        material = saved;
        aa = savedAa;
    }
#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
    // The fixture triangle spans about 40% of the middle scanline. Sampling
    // this row distinguishes the three cameras and any exchanged history.
    struct CameraRow {
        Buffer pixels;
        uint64_t serial = 0, generation = 0;
        unsigned width = 0;
        std::array<float, 16> matrix{};
        void Record(const D3D12SceneImage& image, ID3D12Resource* texture, const float* transform) {
            Check(texture && transform && !pixels, "one texture and matrix per camera sample");
            const auto desc = texture->GetDesc();
            Check(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM &&
                  desc.Width == image.width && desc.Height == image.height && desc.SampleDesc.Count == 1 &&
                  image.width && image.width <= D3D12_TEXTURE_DATA_PITCH_ALIGNMENT / sizeof(DWORD) && image.height,
                  "camera provides a single-sample BGRA texture of the requested size");
            serial = image.frameSerial;
            generation = image.deviceGeneration;
            width = image.width;
            std::copy_n(transform, matrix.size(), matrix.begin());
            Microsoft::WRL::ComPtr<ID3D12Device> device;
            Hr(texture->GetDevice(IID_PPV_ARGS(&device)), "get camera texture device");
            Allocate(device.Get(), pixels, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = texture;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource = pixels.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = {0, {desc.Format, width, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT}};
            const UINT y = image.height / 2;
            const D3D12_BOX row{0, y, 0, width, y + 1, 1};
            constexpr auto readable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            Transition(image.commands, texture, readable, D3D12_RESOURCE_STATE_COPY_SOURCE);
            image.commands->CopyTextureRegion(&to, 0, 0, 0, &from, &row);
            Transition(image.commands, texture, D3D12_RESOURCE_STATE_COPY_SOURCE, readable);
        }
        std::vector<DWORD> Read() const {
            std::vector<DWORD> row(width);
            void* data = nullptr;
            const D3D12_RANGE bytes{0, width * sizeof(DWORD)}, empty{};
            Hr(pixels->Map(0, &bytes, &data), "map camera scanline after submit");
            std::memcpy(row.data(), data, bytes.End);
            pixels->Unmap(0, &empty);
            return row;
        }
    };
#include "d3d12_view_present_checks.inc"
    void CheckCameraViews(Host& host, PlaybackClocks& times) {
        std::array<D3D12SceneView, 3> views{};
        for (unsigned i = 0; i < views.size(); ++i) {
            auto& request = views[i];
            request.id = i + 1;
            request.width = 64;
            request.height = 48;
            std::copy_n(host.World(), 16, request.world);
            std::copy_n(host.World(), 16, request.view);
            std::copy_n(host.World(), 16, request.projection);
            request.view[12] = .5f * float(i) - .5f;
            request.eye = {0.f, 0.f, -2.f, 30.f, true};
        }
        const auto step = fixture.PlaybackPhysicsClock().step;
        // Use a different, non-recursive consumer for both forbidden calls.
        struct ForbiddenCall {
            Host& host;
            const D3D12SceneView& camera;
            bool Rejected() const {
                bool called = false;
                const auto observe = [](void* user, const D3D12SceneImage&) {
                    *static_cast<bool*>(user) = true;
                    return false;
                };
                return !RenderD3D12SceneViews(host.app.get(), host.World(), &camera, 1, observe, &called) && !called;
            }
        } forbidden{host, views.front()};
        const auto cursor = fixture.PlaybackCursorSeconds();
        times = {};
        bool rejected = false;
        std::thread worker([&] { rejected = forbidden.Rejected(); });
        worker.join();
        Check(rejected && !times.deformer.calls && !times.layer.calls && !times.viewport.calls &&
              fixture.CurrentFrame() == 71 && fixture.PlaybackCursorSeconds() == cursor &&
              fixture.PlaybackPhysicsClock().step == step, "worker-thread views are rejected before touching playback");

        enum class Finish { Accept, Cancel, Throw };
        struct Cancelled {};
        struct Capture {
            std::array<CameraRow, 3> current, previous;
            uint64_t step;
            double seconds;
            std::string failure;
            const ForbiddenCall* nested = nullptr;
            Finish finish = Finish::Accept;
            unsigned calls = 0;
            const D3D12SceneLease* held = nullptr;
            CameraRow heldRow;
        };
        const auto collect = [](void* user, const D3D12SceneImage& image) -> bool {
            auto& capture = *static_cast<Capture*>(user);
            try {
                if (++capture.calls == 1 && capture.nested)
                    Check(capture.nested->Rejected(), "a scene consumer cannot recursively start another preview");
                Check(image.commands && image.id && image.id <= capture.current.size() && image.height == 48 &&
                      image.seconds == capture.seconds && image.physicsStep == capture.step,
                      "all cameras borrow the same playback sample and completed physics step");
                Check(bool(image.previousColor) == bool(image.previousWorldViewProjection) &&
                      image.color != image.previousColor, "previous color and matrix form a separate pair");
                const auto index = image.id - 1;
                if (capture.held && capture.calls == 1) {
                    const auto& old = *capture.held;
                    auto* color = old.ReadyColor(image.deviceGeneration);
                    Check(color && color != image.color && old.frameSerial < image.frameSerial,
                          "a leased output cannot become a writable target on a later submission");
                    auto borrowed = image;
                    borrowed.width = old.width;
                    borrowed.height = old.height;
                    capture.heldRow.Record(borrowed, color, old.worldViewProjection.data());
                }
                capture.current[index].Record(image, image.color, image.worldViewProjection);
                if (image.previousColor)
                    capture.previous[index].Record(image, image.previousColor, image.previousWorldViewProjection);
                if (capture.finish != Finish::Accept) {
                    // The list is still open. A submitted copy would overwrite
                    // the marker, even for the first two accepted callbacks.
                    const auto& pixels = capture.current[index].pixels;
                    const D3D12_RANGE empty{}, bytes{0, image.width * sizeof(DWORD)};
                    void* data = nullptr;
                    Hr(pixels->Map(0, &empty, &data), "initialize an unsubmitted camera readback");
                    std::memset(data, 0xa5, bytes.End);
                    pixels->Unmap(0, &bytes);
                    if (capture.calls == capture.current.size()) {
                        if (capture.finish == Finish::Throw) throw Cancelled{};
                        return false;
                    }
                }
                return true;
            } catch (const std::exception& e) { capture.failure = e.what(); return false; }
        };
        const auto reject = [&](auto invalidate) {
            auto bad = views;
            invalidate(bad.back());
            times = {};
            Capture capture{};
            Check(!RenderD3D12SceneViews(&fixture, host.World(), bad.data(), bad.size(), collect, &capture) &&
                  !times.deformer.calls && !times.layer.calls && !times.viewport.calls && capture.failure.empty() &&
                  std::none_of(capture.current.begin(), capture.current.end(), [](const auto& row) { return bool(row.pixels); }),
                  "invalid final camera rejects the entire request before drawing");
        };
        reject([&](auto& v) { v.id = views.front().id; });
        reject([](auto& v) { v.height = 0; });
        reject([](auto& v) { v.samples = 0; });
        reject([](auto& v) { v.samples = 3; });
        reject([](auto& v) { v.samples = 16; });
        reject([](auto& v) { v.width = UINT32_MAX; });
        reject([](auto& v) { v.maximumImageBytes = std::uint64_t(v.width) * v.height * 4 - 1; });
        views[0].maximumImageBytes = std::uint64_t(views[0].width) * views[0].height * 4;
        reject([](auto& v) { v.projection[10] = std::numeric_limits<float>::quiet_NaN(); });

        std::array<std::vector<DWORD>, 3> previousPixels;
        std::array<std::array<float, 16>, 3> previousMatrices{};
        std::array<unsigned, 3> previousSamples{};
        D3D12SceneCapture output;
        output.readback = true;
        std::shared_ptr<const D3D12SceneLease> held;
        std::vector<DWORD> heldRow;
        uint64_t deviceGeneration = 0, lastSerial = 0;
        const auto draw = [&](double frame, bool reset, Finish finish = Finish::Accept) {
            const double seconds = frame / 30.;
            fixture.PlaybackCursorSeconds() = seconds;
            times = {};
            Capture capture{{}, {}, step, seconds, {}, &forbidden, finish};
            capture.held = held.get();
            const auto lastOutput = output.images;
            bool accepted = false;
            try {
                accepted = RenderD3D12SceneViews(&fixture, host.World(), views.data(), views.size(), collect, &capture, &output);
            } catch (const Cancelled&) { throw std::runtime_error("camera exception escaped the host"); }
            const bool completed = WaitD3D12Native();
            if (!capture.failure.empty()) throw std::runtime_error(capture.failure);
            if (!completed || accepted != (finish == Finish::Accept)) throw std::runtime_error(D3D12NativeStatus());
            if (!deviceGeneration) deviceGeneration = times.generation;
            if (!accepted) {
                Check(output.images == lastOutput, "a cancelled camera batch cannot publish any leases");
            } else {
                Check(output.images.size() == views.size(), "publish the complete camera group");
                if (held) {
                    Check(capture.heldRow.Read() == heldRow, "an earlier leased GPU texture survives frame slot reuse");
                    for (const auto& lease : output.images)
                        Check(lease->ReadyColor(deviceGeneration) != held->ReadyColor(deviceGeneration),
                              "every output excludes the retained camera texture");
                }
                for (size_t i = 0; i < views.size(); ++i) {
                    const auto& lease = *output.images[i];
                    const auto& row = capture.current[views[i].id - 1];
                    Check(lease.id == views[i].id && lease.width == views[i].width && lease.height == views[i].height &&
                          lease.samples == views[i].samples &&
                          lease.worldViewProjection == row.matrix && lease.physicsStep == step && lease.seconds == seconds &&
                          lease.frameSerial == times.serial && lease.scene == fixture.SceneGeneration() &&
                          lease.revision == fixture.SceneRevision() && lease.ReadyColor(deviceGeneration) &&
                          !lease.ReadyColor(deviceGeneration + 1), "immutable scene identity and device guard");
                    std::vector<std::uint8_t> pixels{0xab};
                    if (output.readback) {
                        const auto bytes = lease.width * sizeof(DWORD);
                        Check(lease.CopyBgra(pixels) && pixels.size() == bytes * lease.height &&
                              !std::memcmp(pixels.data() + bytes * (lease.height / 2), row.Read().data(), bytes),
                              "leased CPU image removes D3D12 row padding and matches the direct GPU copy");
                    } else {
                        Check(!lease.CopyBgra(pixels) && pixels.size() == 1 && pixels[0] == 0xab,
                              "GPU-only leases never start an implicit transfer");
                    }
                }
            }
            Check(deviceGeneration && times.generation == deviceGeneration && times.serial > lastSerial &&
                  capture.calls == views.size(), "all camera batches advance on the same primary device");
            lastSerial = times.serial;
            Check(times.deformer.Matches(12, seconds) && times.layer.Matches(12, seconds) &&
                  times.viewport.Matches(12, seconds) && fixture.CurrentFrame() == 71 &&
                  fixture.PlaybackCursorSeconds() == seconds && fixture.PlaybackPhysicsClock().step == step,
                  "four views share one deformer, layer and primary pass without advancing playback or physics");
            if (!accepted)
                Check(!D3D12ViewportNeedsRetry() && !std::strcmp(D3D12NativeStatus(), "D3D12 auxiliary views discarded"),
                      "the primary viewport presents even when the final camera cancels");
            for (const auto& request : views) {
                const auto index = request.id - 1;
                const auto& current = capture.current[index];
                const auto& previous = capture.previous[index];
                Check(current.pixels && current.serial == times.serial && current.generation == times.generation &&
                      current.width == request.width && std::equal(current.matrix.begin(), current.matrix.end(), request.view),
                      "each camera uses its own transform on the shared GPU frame");
                auto row = current.Read();
                if (!accepted) {
                    Check(std::all_of(row.begin(), row.end(), [](DWORD pixel) { return pixel == 0xa5a5a5a5u; }),
                          "rejecting the final camera discards every recorded GPU copy");
                    continue;
                }
                const unsigned center = unsigned((1.f + request.view[12]) * .5f * request.width);
                Check((row[center] & 0xffffff) && !(row.front() & 0xffffff) && !(row.back() & 0xffffff),
                      "the triangle is visible at the requested camera offset against the black background");
                const bool valid = !reset && previousPixels[index].size() == row.size() &&
                                   previousSamples[index] == request.samples;
                Check(bool(previous.pixels) == valid, "only a resized or discontinuous view loses its history");
                if (valid) {
                    Check(previous.matrix == previousMatrices[index] && previous.Read() == previousPixels[index],
                          "previous image and matrix follow camera identity across request reordering");
                    if (previous.matrix == current.matrix)
                        Check(row == previousPixels[index], "unchanged camera reproduces its pixels");
                }
                previousPixels[index] = std::move(row);
                previousMatrices[index] = current.matrix;
                previousSamples[index] = request.samples;
            }
            Check(previousPixels[0] != previousPixels[1] && previousPixels[1] != previousPixels[2] &&
                  previousPixels[2] != previousPixels[0], "distinct cameras produce distinct pixels");
        };
        draw(12.25, true);
        held = output.images.front();
        heldRow = previousPixels.front();
        std::swap(views.front(), views.back());
        draw(12.5, false);
        views[1].width = 48;
        views[0].view[12] = .25f;
        draw(12.75, false);
        const auto read = [&](size_t index) {
            std::vector<std::uint8_t> bytes;
            Check(output.images[index]->CopyBgra(bytes), "read resolved camera image");
            return bytes;
        };
        const auto original0 = read(0), original1 = read(1), original2 = read(2);
        views[0].samples = 4;
        views[1].samples = 2;
        draw(12.75, false);
        Check(read(0) != original0 && read(1) != original1 && read(2) == original2,
              "independent 4x and 2x MSAA change coverage only in the requested views");
        const auto resolved = read(0);
        host.retainedImage = output.images.front();
        host.capturedPixels = resolved;
        draw(12.75, false);
        Check(read(0) == resolved, "identical MSAA inputs reproduce the resolved image");
        views[0].samples = views[1].samples = 1;
        draw(12.75, false);
        Check(read(0) == original0 && read(1) == original1 && read(2) == original2,
              "switching off per-view MSAA restores every original pixel");
        std::puts("PASS DX12 mixed 1x/2x/4x view resolves and isolated history");
        output.readback = false;
        for (int repeat = 0; repeat < 5; ++repeat) draw(12.75, false);
        for (auto finish : {Finish::Cancel, Finish::Throw}) {
            {
                const FixtureEdit<float> shift(views[0].view[12], -.25f);
                draw(12.75, false, finish);
            }
            draw(12.75, false); // Previous pixels and transform still come from the accepted camera.
        }
        draw(12.25, true);
        InvalidateD3D12MaterialPreview();
        draw(12.25, true);
        ForgetD3D12Model();
        draw(12.25, true);
        std::vector<std::uint8_t> oldPixels;
        bool copied = false;
        std::thread reader([&] { copied = held->CopyBgra(oldPixels); });
        reader.join();
        Check(copied && !std::memcmp(oldPixels.data() + held->width * 4 * (held->height / 2),
                                    heldRow.data(), heldRow.size() * sizeof(DWORD)),
              "a worker can still read the original image after a model reset");
        std::weak_ptr<const D3D12SceneLease> released = held;
        held.reset();
        Check(released.expired(), "the host does not pin a lease beyond its last reader");
        CheckViewPresent(host, times, views);
        std::puts("PASS DX12 cross-submission leases, readback pitch, cancellation, reuse and worker reads");
        std::puts("PASS DX12 four views, GPU pixels, reordering, resize, rewind, cancellation and thread guards");
    }
#endif
    void CheckPlaybackClocks(Host& host) {
        PlaybackClocks times;
        const FixtureEdit<PlaybackClocks*> capture(clocks, &times);
        const FixtureEdit<OutlineCase> viewport(outlineCase, OutlineCase::OtherPreview);
        const FixtureEdit<int32_t> editor(fixture.CurrentFrame(), 71);
        const FixtureEdit<uint8_t> playing(fixture.PlaybackActive(), 1);
        const FixtureEdit<double> cursor(fixture.PlaybackCursorSeconds(), 0.);
        const auto step = fixture.PlaybackPhysicsClock().step;
        const auto draw = [&](double authoredFrame, int32_t number, double delta, bool discontinuous) {
            times = {};
            const double seconds = authoredFrame / 30.;
            fixture.PlaybackCursorSeconds() = seconds;
            Check(RenderD3D12Native(&fixture, host.World()) && WaitD3D12Native(),
                  "present a sample with a playback cursor separate from the editor");
            Check(times.layer.Matches(number, seconds) && times.viewport.Matches(number, seconds) &&
                  times.deformer.Matches(number, seconds),
                  "layer, viewport and post-skin callbacks receive the same authored time exactly once");
            Check(bool(times.flags & MMS_DX12_DEFORMER_DISCONTINUITY) == discontinuous &&
                  (delta == 0. ? times.delta == 0. : std::abs(times.delta - delta) < 1.e-12),
                  "post-skin resets elapsed time on a backwards seek even within the same authored frame");
            Check(fixture.CurrentFrame() == 71 && fixture.PlaybackCursorSeconds() == seconds &&
                  fixture.PlaybackPhysicsClock().step == step, "drawing preserves both cursors and the solver step");
        };
        draw(12.25, 12, 0., true);
        draw(12.75, 12, .5 / 30., false);
        draw(12.25, 12, 0., true);
        draw(12.50, 12, .25 / 30., false);
        draw(123., 123, 0., true); // (123 / 30.) * 30. is just below the integer.
        draw(-.25, -1, 0., true);
#if MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
        CheckCameraViews(host, times);
#endif
    }
    void CheckTemporalHistory(Host& host) {
        auto& app = *host.app;
        const auto savedAa = app.antialiasing;
        const auto savedFrame = app.CurrentFrame();
        const auto savedRect = app.ViewportRect();
        D3DMATRIX view{};
        Hr(host.device->GetTransform(D3DTS_VIEW, &view), "save view for temporal test");
        app.antialiasing.enabled = true;
        app.antialiasing.algorithm = antialias::Algorithm::Taa;
        lightingCase = LightingCase::Baseline;
        observeTemporal = true;
        float lastJitter = 0, lastX = 0;
        const auto draw = [&](int number, float x, bool continuous) {
            auto moved = view;
            moved._41 = x;
            Hr(host.device->SetTransform(D3DTS_VIEW, &moved), "set temporal camera translation");
            app.CurrentFrame() = number;
            CompositePixel(host);
            Check(temporalFlags & MMS_DX12_FRAME_TEMPORAL_MOTION_VECTORS,
                  "postprocess receives motion after rasterization");
            constexpr auto history = MMS_DX12_FRAME_TEMPORAL_HISTORY_COLOR |
                MMS_DX12_FRAME_TEMPORAL_HISTORY_DEPTH | MMS_DX12_FRAME_TEMPORAL_PREVIOUS_MATRICES;
            if (continuous) {
                Check((temporalFlags & history) == history && !(temporalFlags & MMS_DX12_FRAME_TEMPORAL_DISCONTINUITY) &&
                      previousViewX == lastX && previousJitterX == lastJitter && jitterX != lastJitter,
                      "postprocess borrows the previous presented camera, jitter and surfaces");
            } else {
                Check(!(temporalFlags & history) && (temporalFlags & MMS_DX12_FRAME_TEMPORAL_DISCONTINUITY),
                      "first, jumped and resized frames expose no previous surfaces");
            }
            lastX = x;
            lastJitter = jitterX;
        };
        draw(0, 0.f, false);
        draw(1, .01f, true);
        // Cancel between accumulation samples. The next preview must still
        // borrow the presented camera and jitter from frame 1.
        const auto generation = previewGeneration;
        const auto before = composites;
        auto exportView = view;
        exportView._41 = -.25f;
        Hr(host.device->SetTransform(D3DTS_VIEW, &exportView), "set a distinct export camera");
        app.RecordingWindow() = host.window;
        app.FrameStepPlayback() = 1;
        app.AviOutputWidth() = Host::width;
        app.AviOutputHeight() = Host::height;
        exportPost = true;
        exportSamples = 0;
        const auto reject = [&](ExportStages stages, const char* phase) {
            const FixtureEdit<ExportStages*> callbacks(exportStages, &stages);
            const auto result = RenderD3D12VideoSample(&app, host.World());
            const bool diagnosed = std::strstr(D3D12NativeStatus(), phase) != nullptr;
            bool consumed = false;
            const bool readable = ConsumeD3D12VideoFrames(&app, true,
                [](void* context, const D3D12VideoFrame&) {
                    *static_cast<bool*>(context) = true;
                    return true;
                }, &consumed);
            FinishD3D12VideoExport(&app);
            Check(result == D3D12VideoSample::Failed && diagnosed &&
                  stages.prepared == 1 && stages.preprocessed == unsigned(stages.prepare == MMS_OK) &&
                  !exportSamples && composites == before && !readable && !consumed && !D3D12VideoExportActive(&app),
                  "failed viewport stage reached a later stage or the encoder");
        };
        reject({MMS_E_FAILED, MMS_OK}, "frame prepare");
        reject({MMS_OK, MMS_E_FAILED}, "preprocess");
        reject({MMS_OK, MMS_E_NOT_READY}, "preprocess");
        {
            // Keep the same export renderer after a deliberately failed prepare.
            // The shadow pass submits the deformation early. With shadows off
            // and sorting disabled it is still on the discarded command list.
            ExportStages failed{MMS_E_NOT_READY, MMS_OK};
            PlaybackClocks times{};
            const FixtureEdit<PlaybackClocks*> capture(clocks, &times);
            const FixtureEdit<ExportStages*> callbacks(exportStages, &failed);
            const FixtureEdit<uint8_t> playing(app.PlaybackActive(), 1);
            const FixtureEdit<uint8_t> enabled(app.state.selfShadowEnabled, 1);
            const FixtureEdit<int32_t> mode(app.SelfShadowMode(), 1);
            const FixtureEdit<unsigned> limit(app.ShadowResolutionLimit(), 1024);
            const FixtureEdit<TransparentSortPrecision> sort(app.TransparentMaterialSortPrecision(),
                                                            TransparentSortPrecision::Off);
            const FixtureEdit<int32_t> output(app.state.recordedFrameCount, 0);
            const FixtureEdit<double> cursor(app.PlaybackCursorSeconds(), 1.);
            const auto retry = [&](bool shadows, double expectedDelta, bool reset) {
                times = {};
                app.state.selfShadowEnabled = shadows;
                const auto result = RenderD3D12VideoSample(&app, host.World());
                std::printf("export retry output=%d shadows=%u dt=%.8f flags=%x status=%s\n",
                    app.state.recordedFrameCount, unsigned(shadows), times.delta, times.flags, D3D12NativeStatus());
                Check(result == D3D12VideoSample::Failed && std::strstr(D3D12NativeStatus(), "frame prepare") &&
                      times.deformer.calls == 1 && !times.viewport.calls && !failed.preprocessed &&
                      bool(times.flags & MMS_DX12_DEFORMER_DISCONTINUITY) == reset &&
                      std::abs(times.delta - expectedDelta) < 1.e-12,
                      "only submitted deformations advance the export clock on failure");
            };
            retry(true, 0., true);
            ++app.state.recordedFrameCount;
            app.PlaybackCursorSeconds() += 1. / 30.;
            retry(false, 1. / 30., false);
            retry(true, 1. / 30., false);
            retry(true, 0., false);
            FinishD3D12VideoExport(&app);
            std::puts("PASS DX12 post-skin retry clock after submitted and discarded geometry");
        }
        // The producer may report success after the host has failed to
        // allocate the camera. Neither recording list may reach the encoder.
        for (const auto test : {CameraCase::IgnorePreprocess, CameraCase::Reject, CameraCase::Ignore}) {
            const FixtureEdit<CameraCase> step(cameraCase, test);
            const FixtureEdit<uint64_t> device(cameraGeneration, 0);
            const auto callbacks = cameraCallbacks;
            reject({MMS_OK, MMS_OK}, "view color");
            Check(error.empty() && cameraCallbacks == callbacks + 1 && cameraGeneration,
                  "failed export camera reached no later recorder");
        }
        std::puts("PASS DX12 export camera allocation failure and ignored errors on both command lists");
        {
            // DXFX12 explicitly skips both optional stages when effects are off.
            ExportStages skipped{MMS_E_NOT_FOUND, MMS_E_NOT_FOUND};
            const FixtureEdit<ExportStages*> callbacks(exportStages, &skipped);
            const auto result = RenderD3D12VideoSample(&app, host.World());
            FinishD3D12VideoExport(&app);
            Check(result == D3D12VideoSample::Pending && skipped.prepared == 1 && skipped.preprocessed == 1 &&
                  exportSamples == 1 && composites == before, "optional stages blocked the main recorder");
            exportSamples = 0;
        }
        std::puts("PASS DX12 export viewport prepare, preprocess failures and optional skips");
        const auto sample = RenderD3D12VideoSample(&app, host.World());
        const bool started = D3D12VideoExportActive(&app);
        // Disturb all three live transforms between samples of one output.
        D3DMATRIX projection{};
        Hr(host.device->GetTransform(D3DTS_PROJECTION, &projection), "save export projection");
        auto changed = projection;
        changed._11 += .375f;
        Hr(host.device->SetTransform(D3DTS_PROJECTION, &changed), "change projection between export samples");
        Hr(host.device->SetTransform(D3DTS_VIEW, &view), "restore preview view during export");
        auto world = host.identity;
        world._41 = .75f;
        const auto repeated = RenderD3D12VideoSample(&app, &world._11);
        Hr(host.device->SetTransform(D3DTS_PROJECTION, &projection), "restore projection after export");
        FinishD3D12VideoExport(&app);
        const bool cancelled = !D3D12VideoExportActive(&app);
        exportPost = false;
        app.RecordingWindow() = nullptr;
        app.FrameStepPlayback() = 0;
        app.AviOutputWidth() = app.AviOutputHeight() = 0;
        Check(started && sample == D3D12VideoSample::Pending && repeated == D3D12VideoSample::Pending &&
              exportSamples == 2 && exportCamera.view[12] == exportView._41 && cancelled &&
              pendingGeneration && pendingGeneration != generation && composites == before,
              "both accumulation samples use the first camera before export cancellation");
        draw(2, .02f, true);
        Check(generation && previewGeneration == generation, "cancelled export preserves preview generation");
        draw(99, .03f, false);
        draw(1, .04f, false);
        draw(2, .05f, true);
        app.ViewportRect().right -= 8;
        draw(3, .06f, false);
        draw(4, .07f, true);
        observeTemporal = false;
        lightingCase = LightingCase::Off;
        app.ViewportRect() = savedRect;
        app.CurrentFrame() = savedFrame;
        app.antialiasing = savedAa;
        Hr(host.device->SetTransform(D3DTS_VIEW, &view), "restore view after temporal test");
    }
    void CheckPathOutlines(Host& host, Geometry& geometry) {
        // A back-facing shell sits in front of a white triangle. The preview and
        // the beauty layer each replace the entire frame with solid blue.
        host.app->EditMode() = ViewportEditMode::None;
        host.app->CameraPerspective() = 1;
        geometry.Set(true, false);
        std::swap(geometry.indices[8], geometry.indices[10]);
        // The rear shell stays within clip depth in both modes. Start with
        // a distant body so a missing DXFX fallback changes the center pixel.
        geometry.record->edgeScale = 14.f;
        geometry.materials[0].doubleSided = 1;
        geometry.materials[0].diffuse[3] = 1.f;
        for (auto i : {9u, 2u, 7u}) geometry.vertices[i].position[2] = .94f;
        for (auto i : {10u, 3u, 8u}) {
            auto& v = geometry.vertices[i];
            v.position[2] = .30f;
            v.normal[0] = .8f;
            v.normal[2] = .6f;
            v.edgeDisabled = false;
        }
        plugins::InvalidateSceneBind(geometry.record.get(), MMS_CHANNEL_MESH);
        const auto draw = [&](OutlineCase test) {
            outlineCase = test;
            return CompositePixel(host);
        };
        auto& aa = host.app->antialiasing;
        aa.silhouetteHullEnabled = false;
        Check(draw(OutlineCase::OtherLayer) == 0xff && draw(OutlineCase::OtherPreview) == 0xff,
              "unrelated viewport passes and layers retain their output");
        {
            // A rejected independent list must discard even the blue clear
            // recorded before the camera failed. The postprocess still runs.
            const auto sample = [&](CameraCase test) {
                const FixtureEdit<CameraCase> step(cameraCase, test);
                const auto before = cameraCallbacks;
                const auto pixel = draw(OutlineCase::OtherPreview);
                Check(cameraCallbacks == before + 1, "preview camera callback executed once");
                return pixel;
            };
            const auto baseline = sample(CameraCase::Baseline);
            Check(baseline != 0xff && sample(CameraCase::Reject) == baseline &&
                  sample(CameraCase::Ignore) == baseline && sample(CameraCase::Retry) == 0xff,
                  "failed camera discards only the plugin's preview list and the next recording succeeds");
            std::puts("PASS DX12 preview camera allocation failure, ignored error, native fallback and retry");
        }
        for (bool fitted : {false, true}) {
            aa.silhouetteHullEnabled = fitted;
            edgeChoice = EdgeChoice::Native;
            Check(draw(OutlineCase::Preview) == 0 && draw(OutlineCase::Beauty) == 0 &&
                  draw(OutlineCase::FailedPreview) == 0, "native outline survives DXR and preview fallback");
            const auto half = draw(OutlineCase::EarlierLayer);
            Check((half == 127 || half == 128) && draw(OutlineCase::LaterLayer) == 0xff,
                  "half-opacity beauty respects both earlier and later layers");
            for (auto choice : {EdgeChoice::EmptyFx, EdgeChoice::EmptyOther, EdgeChoice::Hidden, EdgeChoice::Custom}) {
                edgeChoice = choice;
                const auto before = edgeSubmissions;
                const DWORD expected = choice == EdgeChoice::EmptyFx ? 0u : 0xffu;
                Check(draw(OutlineCase::Preview) == expected && draw(OutlineCase::Beauty) == expected &&
                      edgeSubmissions == before + 2, "only an empty DXFX12 edge script falls back to native outlines");
            }
            edgeChoice = EdgeChoice::Native;
            geometry.materials[0].doubleSided = 0;
            Check(draw(OutlineCase::Preview) == 0xff && draw(OutlineCase::Beauty) == 0xff,
                  "DXR honors disabled model outlines");
            geometry.materials[0].doubleSided = 1;
            std::printf("PASS DX12 %s outlines with DXFX edge selection, fallback and suppression\n",
                        fitted ? "fitted" : "original");
        }

        // Move the body between the classic and fitted shells. Check the
        // same occlusion after switching between single and multiple targets.
        for (auto i : {9u, 2u, 7u}) geometry.vertices[i].position[2] = .36f;
        plugins::InvalidateSceneBind(geometry.record.get(), MMS_CHANNEL_MESH);
        aa.enabled = true;
        for (auto algorithm : {antialias::Algorithm::Msaa4, antialias::Algorithm::Fxaa,
                               antialias::Algorithm::Msaa4, antialias::Algorithm::Fxaa}) {
            aa.algorithm = algorithm;
            aa.silhouetteHullEnabled = false;
            Check(draw(OutlineCase::Preview) == 0 && draw(OutlineCase::Beauty) == 0,
                  "original outline remains in front of the occluder");
            aa.silhouetteHullEnabled = true;
            Check(draw(OutlineCase::Preview) == 0xff && draw(OutlineCase::Beauty) == 0xff,
                  "fitted outline stays behind the occluder");
        }
        geometry.materials[0].doubleSided = 0;
        aa.silhouetteHullEnabled = false;
    }
    void Verify(unsigned frame, const Geometry& geometry, bool secondFirst = false) {
        if (!error.empty()) throw std::runtime_error(error);
        MmsObjectRef live{};
        Check(modelObject.generation && (modelObject.id.lo || modelObject.id.hi) &&
              plugins::FindSceneObjectIdentity(geometry.record.get(), live) && plugins::Same(live, modelObject),
              "GPU deformer range carries the current scene object identity and generation");
        Check(calls == frame && deforms == frame && queries >= frame && readback,
              "each frame records a deformer, producer and depth composite");
        if (ProbeCameraQuota(frame)) {
            Check(cameraReadback != nullptr, "camera quota probe recorded");
            void* bytes = nullptr;
            Hr(cameraReadback->Map(0, nullptr, &bytes), "map accepted camera pixels");
            DWORD blue{}, green{};
            std::memcpy(&blue, bytes, sizeof(blue));
            std::memcpy(&green, static_cast<const char*>(bytes) + alignment, sizeof(green));
            const D3D12_RANGE empty{};
            cameraReadback->Unmap(0, &empty);
            Check(blue == 0xff0000ff && green == 0xff00ff00, "camera layers before and after a rejected list survive");
            if (frame == 38) std::puts("PASS DX12 camera quota, rejected layer rollback and accepted pixel readback");
        }
        Result result{};
        void* data = nullptr;
        Hr(readback->Map(0, nullptr, &data), "map layer geometry after queue completion");
        std::memcpy(&result, data, sizeof(result));
        DWORD pixel = 0;
        std::memcpy(&pixel, static_cast<const char*>(data) + pixelOffset, sizeof(pixel));
        D3D12_RANGE empty{};
        readback->Unmap(0, &empty);
        for (unsigned i = 0; i < modelIndices; ++i) {
            const unsigned source = secondFirst ? (i + 3) % 6 : i;
            Check(authored[i] == geometry.indices[2 * i], "material query always reads authored PMD indices");
            Check(result.indices[i] == geometry.indices[2 * source],
                  "layer reads triangles sorted by post-skin GPU depth or in authored order when unsorted");
            if (movingDepth > 0)
                Check(result.beforeSort[i] == geometry.indices[2 * i], "deformer reads authored model indices");
        }
        if (second) {
            const auto* indices = static_cast<const WORD*>(second->indices);
            for (unsigned i = 0; i < second->indexCount; ++i)
                Check(authored[modelIndices + i] == 12u + indices[2 * i] &&
                      result.indices[modelIndices + i] == authored[modelIndices + i],
                      "CPU material indices match the rebased GPU stream exactly");
        }
        if (frame == 1) std::copy_n(result.indices + modelIndices, 3, accessoryIndices.begin());
        if (accessoryElements)
            Check(std::equal(accessoryIndices.begin(), accessoryIndices.end(), result.indices + TotalIndices() - accessoryElements),
                  "the GPU index buffer reflects an accessory-only edit");
        const auto& input = result.live;
        const auto& bind = result.bind;
        const auto& source = second ? *second : *geometry.record;
        const auto& bone = source.boneTable[source.boneCount - 1];
        Check(!std::memcmp(result.bone.matrix, bone.matInit, sizeof(result.bone.matrix)),
              "borrowed bone buffer contains this submission's full matInit transform");
        Check(input.type == 1 && bind.type == 1 && input.weights[0] == (second ? .25f : 1.f) &&
              bind.weights[0] == input.weights[0] && bind.bones[0] == 0 && bind.bones[1] == (second ? 1 : 0) &&
              input.bones[0] == (second ? 1 : 0) && input.bones[1] == (second ? 2 : 0),
              "PMD BDEF2 weights and local versus packed bone numbers survive GPU upload");
        if (!second) {
            Check(input.uv[0] == geometry.vertices[0].uv[0] && bind.uv[0] == input.uv[0],
                  "same-address replacement refreshes live and bind UVs together");
        }
        const float baseX = second ? second->morph0Table[0].offset[0] : 0.f;
        const float posedX = second ? baseX + 2.f * second->morphs[1].value : baseX;
        Check(bind.position[0] == baseX && input.position[0] == posedX,
              "binding pose excludes the active vertex morph retained by the packed input");
        Check(std::abs(result.skinnedX - (posedX + (1.f - input.weights[0]) * bone.matInit[12])) < 1.e-5f,
              "GPU skin output matches the accepted morph, BDEF2 weights and live bone translation");
        Check(result.marker == float(frame), "layer reads this frame's GPU deformation");
        Check((frame & 1) ? (pixel & 0xffffff) == 0xff : (pixel & 0xffff00) != 0,
              "near blue layer covers the model and far blue layer stays behind it");
    }
};

void LayerChecks(Host& host, Geometry& geometry, bool debug) {
    static constexpr char triangle[] = "xof 0303txt 0032\nMesh tri {3;-1;0;0;,0;1;0;,1;0;0;;1;3;0,1,2;;"
        "MeshMaterialList {1;1;0;;Material {1;1;1;1;;1;0;0;0;;0;0;0;;}}}";
    void* mesh = nullptr;
    DWORD count = 0;
    Hr(d3dx::Get().loadMeshFromXInMemory(triangle, sizeof(triangle) - 1, 0x220, host.device, nullptr,
        nullptr, nullptr, &count, &mesh), "load one accessory triangle in memory");
    Microsoft::WRL::ComPtr<IUnknown> owner;
    owner.Attach(static_cast<IUnknown*>(mesh));
    D3DMATERIAL9 material{};
    material.Diffuse = {1, 1, 1, 1};
    mdl::AccessoryRecord accessory{};
    accessory.mesh = mesh;
    accessory.materials = &material;
    accessory.materialCount = accessory.visible = 1;
    accessory.scale = accessory.opacity = 1;
    accessory.position[0] = 10;
    accessory.parentModel = accessory.parentBone = -1;
    host.app->AccessorySlot(0) = &accessory;
    struct Detach { Host& host; ~Detach() { host.app->AccessorySlot(0) = nullptr; } } detach{host};
    host.app->antialiasing.initialized = true;
    host.app->antialiasing.enabled = false;
    geometry.materials[0].diffuse[3] = 1.f;
    LayerProbe probe(*host.app);
    auto* model = host.app->ModelSlot(0);
    MmsObjectRef absent{};
    Check(!plugins::FindSceneObjectIdentity(model, absent), "a new model has no preallocated scene reference");
    probe.modelIndices = geometry.record->indexCount;
    probe.failAfterWrite = true;
    Check(!RenderD3D12Native(host.app.get(), host.World()) && probe.error.empty() &&
          probe.deforms == 1 && !probe.calls && !probe.composites &&
          std::strstr(D3D12NativeStatus(), "post-skin deformer failed"),
          "discard partially deformed geometry before layers or postprocessing");
    host.app->RecordingWindow() = host.window;
    host.app->FrameStepPlayback() = 1;
    host.app->AviOutputWidth() = Host::width;
    host.app->AviOutputHeight() = Host::height;
    Check(RenderD3D12VideoSample(host.app.get(), host.World()) == D3D12VideoSample::Inactive &&
          std::strstr(D3D12NativeStatus(), "no main or postprocess opt-in") && probe.deforms == 1,
          "layer and GPU registrations alone report the legacy export route");
    FinishD3D12VideoExport(host.app.get());
    probe.exportPost = true;
    probe.upload.Reset();
    probe.readback.Reset();
    Check(RenderD3D12VideoSample(host.app.get(), host.World()) == D3D12VideoSample::Failed &&
          std::strstr(D3D12NativeStatus(), "post-skin deformer failed") && probe.deforms == 2 &&
          probe.error.empty() && !probe.calls && !probe.composites,
          "partial post-skin output never reaches the encoder or remaining export stages");
    FinishD3D12VideoExport(host.app.get());
    probe.exportPost = false;
    host.app->RecordingWindow() = nullptr;
    host.app->FrameStepPlayback() = 0;
    host.app->AviOutputWidth() = host.app->AviOutputHeight() = 0;
    probe.failAfterWrite = false;
    probe.deforms = 0;
    probe.upload.Reset();
    probe.readback.Reset();
    Microsoft::WRL::ComPtr<IUnknown> reversed;
    for (unsigned frame = 1; frame <= 32; ++frame) {
        // Keep nonzero inputs stable across the whole accumulation sequence.
        const LayerProbe::FixtureEdit<float> direction(host.app->GravityY(), -1.f);
        const LayerProbe::FixtureEdit<float> magnitude(host.app->GravityMagnitude(), 9.8f);
        const LayerProbe::FixtureEdit<uint8_t> ground(host.app->GroundShadowEnabled(), 1);
        const LayerProbe::FixtureEdit<float> alpha(host.app->ProjectedShadowDiffuseAlpha(), .5f);
        if (frame == 5) geometry.Set(true, true);
        if (frame == 9) geometry.Set(true, false);
        if (frame == 13) geometry.materials[0].diffuseMirror[0] = .75f;
        if (frame == 17) host.app->TransparentMaterialSortPrecision() = TransparentSortPrecision::Standard;
        if (frame == 21) host.app->TransparentMaterialSortPrecision() = TransparentSortPrecision::Off;
        if (frame == 25) accessory.position[0] = 11;
        if (frame == 29) {
            void* replacement = nullptr;
            Hr(d3dx::CloneMeshFvf(mesh, 0x221, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1,
                                  host.device, &replacement), "clone accessory with 32-bit indices");
            reversed.Attach(static_cast<IUnknown*>(replacement));
            Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> buffer;
            Hr(d3dx::MeshIndexBuffer(replacement, &buffer), "read replacement accessory indices");
            void* data = nullptr;
            Hr(buffer->Lock(0, 3 * sizeof(uint32_t), &data, 0), "lock replacement accessory indices");
            auto* indices = static_cast<uint32_t*>(data);
            std::swap(indices[0], indices[1]);
            Hr(buffer->Unlock(), "reverse the accessory triangle");
            std::swap(probe.accessoryIndices[0], probe.accessoryIndices[1]);
            accessory.mesh = replacement;
        }
        probe.modelIndices = geometry.record->indexCount;
        const auto previous = probe.revision;
        const auto previousSurface = probe.surfaceRevision;
        Check(RenderD3D12Native(host.app.get(), host.World()) && WaitD3D12Native(),
              "submit layer and scene then wait for completion");
        probe.Verify(frame, geometry);
        Check((previous != probe.revision) == ((frame - 1) % 4 == 0),
              "only topology, material, sorting or accessory edits invalidate this static layer");
        Check((previousSurface != probe.surfaceRevision) == ((frame - 1) % 4 == 0),
              "surface edits also invalidate the cached FX atlas");
        Check(D3D12ViewportPassNeedsFrame() == ((frame - 1) % 4 < 2),
              "layer requests stop after three samples until the scene changes");
    }
    // Move only the first triangle across the other triangle (z = .8).
    // Reuse each slot at both depths, then disable sorting without changing the mesh.
    geometry.materials[0].diffuse[3] = .5f;
    host.app->TransparentMaterialSortPrecision() = TransparentSortPrecision::Standard;
    for (unsigned i = 0; i < 3; ++i) probe.movingFace[i] = geometry.indices[2 * i];
    for (unsigned frame = 33; frame <= 41; ++frame) {
        const bool sorting = frame < 39;
        if (!sorting) host.app->TransparentMaterialSortPrecision() = TransparentSortPrecision::Off;
        probe.movingDepth = sorting && (frame & 1) ? .9f : .2f;
        Check(RenderD3D12Native(host.app.get(), host.World()) && WaitD3D12Native(),
              "submit and complete post-skin depth reversal");
        probe.Verify(frame, geometry, sorting && probe.movingDepth < .8f);
    }
    const auto first = probe.modelObject;
    const auto draw = [&](unsigned frame, uint32_t slot) {
        probe.modelSlot = slot;
        Check(RenderD3D12Native(host.app.get(), host.World()) && WaitD3D12Native(),
              "submit a post-skin frame after a model identity change");
        probe.Verify(frame, geometry);
    };
    // A slot change does not replace the object. An undo does replace its generation.
    std::swap(host.app->ModelSlot(0), host.app->ModelSlot(3));
    draw(42, 3);
    Check(plugins::Same(first, probe.modelObject), "the same model keeps its identity after a slot change");
    host.app->ModelSlot(3) = nullptr;
    plugins::PrepareObjectPresence(model, first.id, false)->Publish();
    Check(!plugins::FindSceneObjectIdentity(model, absent), "a retained deleted model cannot be resolved");
    plugins::PrepareObjectPresence(model, first.id, true)->Publish();
    host.app->ModelSlot(0) = model;
    draw(43, 0);
    const auto restored = probe.modelObject;
    Check(plugins::Same(first.id, restored.id) && restored.generation != first.generation,
          "restoring a retained model keeps the ID and refreshes the generation");
    plugins::ForgetSceneObject(model);
    geometry.vertices[0].uv[0] = .625f;
    draw(44, 0);
    Check(!plugins::Same(restored.id, probe.modelObject.id) && restored.generation != probe.modelObject.generation,
          "same-address reuse does not inherit the old reference");

    // Keep the second model offscreen so the existing composite checks still
    // sample only the first model. Its material table includes an empty row.
    auto extra = std::make_unique<mdl::ModelRecord>();
    auto vertices = geometry.vertices;
    for (auto& vertex : vertices) vertex.position[0] += 10.f;
    auto indices = geometry.indices;
    std::array<mdl::BoneRecord, 2> bones{geometry.bones[0], geometry.bones[0]};
    vertices[0].bone[1] = 1;
    vertices[0].weightPercent = 25;
    mdl::PmdVertexMorphEntry base{0, {10.f, 0.f, 0.f}}, delta{0, {2.f, 0.f, 0.f}};
    std::array<mdl::MorphRecord, 2> morphs{};
    morphs[0].vertexEntries = &base;
    morphs[1].vertexEntries = &delta;
    morphs[0].offsetCount = morphs[1].offsetCount = 1;
    morphs[1].type = 1;
    morphs[1].value = .25f;
    extra->morph0Table = &base;
    extra->morph0Count = 1;
    extra->morphs = morphs.data();
    extra->morphCount = unsigned(morphs.size());
    std::array<mdl::ModelMaterialRecord, 3> materials;
    materials.fill(geometry.materials[0]);
    materials[0].faceVertexCount = materials[2].faceVertexCount = 3;
    materials[1].faceVertexCount = 0;
    extra->rawVertices = vertices.data(); extra->vertexCount = unsigned(vertices.size());
    extra->indices = indices.data(); extra->indexCount = 6;
    extra->boneTable = bones.data(); extra->boneCount = unsigned(bones.size());
    extra->materials = materials.data(); extra->materialCount = unsigned(materials.size());
    extra->comboSelIndex = extra->loadComplete = 1;
    host.app->ModelSlot(5) = reinterpret_cast<unsigned char*>(extra.get());
    struct DetachSecond {
        Host& host;
        ~DetachSecond() {
            auto* raw = host.app->ModelSlot(5);
            host.app->ModelSlot(5) = nullptr;
            plugins::ForgetSceneObject(raw);
            model_vertex_cache::Forget(raw);
        }
    } second{host};
    probe.second = extra.get();
    for (auto& index : probe.accessoryIndices) index += extra->vertexCount;
    draw(45, 0);
    const auto initial = probe.secondTopology;
    const auto initialBind = probe.bindAddress;
    Check(initialBind != 0, "bind buffer has a GPU address");
    host.app->AccessoryRenderSplitOrder() = 1; // Draw order changes without repacking the index stream.
    for (unsigned frame = 46; frame <= 48; ++frame) {
        bones[1].matInit[12] = float(frame - 45);
        morphs[1].value = float(frame - 44) * .25f;
        draw(frame, 0);
        Check(probe.secondTopology == initial, "material topology survives draw-order changes and frame-slot reuse");
    }
    std::swap(materials[0].faceVertexCount, materials[1].faceVertexCount);
    draw(49, 0);
    Check(probe.secondTopology != initial, "moving only a material boundary invalidates topology");
    const auto repartitioned = probe.secondTopology;
    std::swap(indices[0], indices[2]);
    draw(50, 0);
    Check(probe.secondTopology != repartitioned, "same-sized index edits invalidate material topology");
    Check(probe.bindAddress == initialBind, "pose, order and triangle changes do not re-upload the bind vertices");
    // No accompanying pose or pointer change should be needed.
    base.offset[0] += 2.f;
    plugins::InvalidateSceneBind(extra.get(), MMS_CHANNEL_MESH);
    draw(51, 0);
    Check(probe.bindAddress != initialBind, "a committed in-place bind edit uses a new immutable upload");
    const auto textureRevision = probe.textureRevision;
    for (unsigned frame = 52; frame <= 54; ++frame) {
        accessory.visible = frame == 53;
        probe.accessoryElements = accessory.visible ? 3u : 0u;
        draw(frame, 0);
        Check(probe.textureRevision == textureRevision, "hiding or showing a loaded accessory keeps cached textures");
    }
    host.app->AccessorySlot(0) = nullptr;
    draw(55, 0);
    Check(probe.textureRevision != textureRevision, "detaching a hidden accessory invalidates cached textures");
    const auto stableSurface = probe.surfaceRevision, oldView = probe.revision;
    D3DMATRIX view{};
    Hr(host.device->GetTransform(D3DTS_VIEW, &view), "read camera before atlas reuse");
    auto shifted = view;
    shifted._41 += .01f;
    Hr(host.device->SetTransform(D3DTS_VIEW, &shifted), "move only the camera");
    draw(56, 0);
    Check(probe.revision != oldView && probe.surfaceRevision == stableSurface,
          "camera motion resets the image but preserves the static FX atlas");
    Hr(host.device->SetTransform(D3DTS_VIEW, &view), "restore camera after atlas reuse");
    host.app->LightDirection()[0] = .25f;
    draw(57, 0);
    Check(probe.surfaceRevision != stableSurface, "relighting invalidates the static FX atlas");
    host.app->LightDirection()[0] = 0;
    std::puts("PASS DX12 FX atlas revision across camera, geometry, material and lighting edits");
    std::puts("PASS DX12 texture cache revision across accessory visibility changes and removal");
    std::puts("PASS DX12 post-skin material ranges, empty spans, rebased CPU/GPU indices and topology revisions");
    std::puts("PASS DX12 GPU bind and morphed vertices, rebased weights, current bone matrices and skinned output");
    probe.CheckNativeLighting(host, geometry);
    std::puts("PASS DX12 native indirect and direct light, coverage, depth, MSAA and fallback");
    probe.CheckTemporalHistory(host);
    std::puts("PASS DX12 postprocess temporal history, export cancellation, motion, seeks and resize");
    probe.CheckPathOutlines(host, geometry);
    std::puts("PASS DX12 native outlines with DXR preview and beauty, occlusion, MSAA, FXAA and fallback");
    probe.CheckPlaybackClocks(host);
    std::puts("PASS DX12 playback timestamps, fractional rewind and post-skin discontinuity");
    plugins::ForgetSceneObject(model);
    Hidden(host);
    Check(!debug || probe.messages, "read D3D12 debug queue");
    if (probe.messages) {
        for (UINT64 i = 0; i < probe.messages->GetNumStoredMessagesAllowedByRetrievalFilter(); ++i) {
            SIZE_T size = 0;
            Hr(probe.messages->GetMessage(i, nullptr, &size), "read debug message size");
            std::vector<char> storage(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            Hr(probe.messages->GetMessage(i, message, &size), "read debug message");
            Check(message->Severity > D3D12_MESSAGE_SEVERITY_ERROR, message->pDescription);
        }
    }
    std::printf("PASS DX12 layer GPU readback, depth composite, accessory bounds, idle convergence; slots=0x%x debug=%d\n",
                probe.slots, int(debug));
}
