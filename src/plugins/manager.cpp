#include "manager.hpp"
#include "dx12_postprocess_host.hpp"
#include "dx12_readback_host.hpp"
#include "mikumikustudio/legacy_mme_bootstrap.hpp"
#include "mikumikustudio/system_settings.hpp"
#include <mms/settings.h>
#include "mikumikustudio/mme_render_startup.hpp"
#include "ui_preferences_file.hpp"
#include "edit_store.hpp"
#include "ui_refresh_binding.hpp"
#include "ui_property_refresh.hpp"
#include "render_image_store.hpp"
#include "evaluation_store.hpp"
#include "physics_solver_registry.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "physics_simulation.hpp"
#endif
#include <mms/dx12_viewport.h>
#include <mms/dx12_depth.hpp>
#include <mms/dx12_depth_transfer.h>
#include <mms/dx12_sampler_defaults.h>
#include <mms/dx12_export_history.h>
#include "mikumikustudio/sampler_defaults.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include <mms/dx12_material.h>
#include <mms/events.h>
#include <mms/tasks.h>
#include <mms/ui_style.h>
#include <mms/ui_canvas.h>
#include <mms/animation_time.h>
#include <mms/topology.h>
#include <mms/schema_data.h>
#include <mms/format_provider.h>
#include <mms/compute_deformer.h>
#include <mms/animation_layers.h>
#include <mms/parameter_tracks.h>
#include "mikumikustudio/frame_limits.hpp"
#include <wrl/client.h>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <numeric>
#include <thread>
#include <utility>

namespace mikumikustudio::plugins {
namespace {
constexpr uint32_t kDx12VideoExportModes = MMS_DX12_VIDEO_EXPORT_OPAQUE | MMS_DX12_VIDEO_EXPORT_ALPHA |
    MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE | MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA |
    MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE | MMS_DX12_VIDEO_EXPORT_STILL_ALPHA;
constexpr uint32_t kAccessoryAttachmentRowBudget = 1024u * 1024u;
constexpr uint32_t kSceneEditSourceFlags = MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE;
// A private non-address domain also prevents an old 32-bit alias, slot index
// or canonical host pointer from accidentally naming the active scope.
constexpr MmsHandle kHostSceneEditSourceEnd = UINT64_C(0x4D4D53FFFFFFFFFF);
std::atomic<MmsHandle> nextHostSceneEditSource{UINT64_C(0x4D4D530000000001)};

// Measure the allocator-rebound shared control block rather than estimating
// weak-reference overhead. The counter is used only during construction;
// deallocation never dereferences its now-expired stack address.
template<class T> struct SceneEditSourceAllocator {
    using value_type = T;
    uint64_t* bytes = nullptr;
    explicit SceneEditSourceAllocator(uint64_t* value = nullptr) noexcept : bytes(value) {}
    template<class U> SceneEditSourceAllocator(const SceneEditSourceAllocator<U>& value) noexcept : bytes(value.bytes) {}
    T* allocate(size_t count) {
        if (count > (std::numeric_limits<size_t>::max)() / sizeof(T)) throw std::bad_alloc();
        auto* result = std::allocator<T>{}.allocate(count);
        if (bytes) *bytes = uint64_t(count) * sizeof(T);
        return result;
    }
    void deallocate(T* value, size_t count) noexcept { std::allocator<T>{}.deallocate(value, count); }
    template<class U> bool operator==(const SceneEditSourceAllocator<U>&) const noexcept { return true; }
    template<class U> bool operator!=(const SceneEditSourceAllocator<U>&) const noexcept { return false; }
};
template<class T, class... Args> std::shared_ptr<T> ChargedSceneEditSource(Args&&... args) {
    auto candidate = std::make_unique<T>(std::forward<Args>(args)...);
    uint64_t controlBytes = 0;
    auto result = std::shared_ptr<T>(candidate.release(), std::default_delete<T>{},
        SceneEditSourceAllocator<T>{&controlBytes});
    result->controlBytes = controlBytes;
    return result;
}
uint64_t SceneEditSourceCharge(uint64_t first, uint64_t second) noexcept {
    return second > UINT64_MAX - first ? UINT64_MAX : first + second;
}
struct HostSceneEditSourceState {
    const DWORD thread;
    std::atomic<bool> alive{true};
    std::atomic<MmsHandle> active{0};
    std::weak_ptr<SceneEditSourceProof> wrapped;
    uint64_t controlBytes = 0;
    bool preparing = false;
    explicit HostSceneEditSourceState(DWORD value) noexcept : thread(value) {}
    void Retire() noexcept {
        alive.store(false, std::memory_order_release);
        active.store(0, std::memory_order_release);
    }
};
struct WrappedSceneEditSourceProof final : SceneEditSourceProof {
    std::weak_ptr<HostSceneEditSourceState> lifetime;
    std::weak_ptr<SceneEditSourceProof> original;
    const DWORD thread;
    const MmsHandle handle;
    uint64_t controlBytes = 0, retainedBytes = UINT64_MAX;
    WrappedSceneEditSourceProof(const std::shared_ptr<HostSceneEditSourceState>& state,
        const std::shared_ptr<SceneEditSourceProof>& source, MmsHandle id) noexcept
        : lifetime(state), original(source), thread(state->thread), handle(id) {}
    MmsResult Query(MmsSceneEditSourceV1& out) const noexcept override {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        const auto state = lifetime.lock();
        if (!state || !state->alive.load(std::memory_order_acquire)) return MMS_E_NOT_READY;
        if (state->active.load(std::memory_order_acquire) != handle) return MMS_E_STALE;
        const auto source = original.lock();
        if (!source) return MMS_E_STALE;
        MmsSceneEditSourceV1 candidate{Header<MmsSceneEditSourceV1>(), 0,
            MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, 0};
        if (const auto result = source->Query(candidate)) return result;
        if (candidate.h.size != sizeof(candidate) || candidate.h.major != 1 || candidate.h.minor != 0 ||
            (candidate.flags & ~kSceneEditSourceFlags) ||
            ((candidate.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE) && !(candidate.flags & MMS_SCENE_EDIT_SOURCE_READABLE)))
            return MMS_E_FAILED;
        if (!state->alive.load(std::memory_order_acquire)) return MMS_E_NOT_READY;
        if (state->active.load(std::memory_order_acquire) != handle) return MMS_E_STALE;
        candidate.source = handle;
        candidate.kind = MMS_SCENE_EDIT_SOURCE_HOST_COMMAND;
        out = candidate;
        return MMS_OK;
    }
    uint64_t RetainedBytes() const noexcept override { return retainedBytes; }
};
class HostSceneEditSourceScope final : public ScopedHostSceneEditSource {
    std::shared_ptr<HostSceneEditSourceState> lifetime_;
    std::shared_ptr<SceneEditSourceProof> original_, wrapped_;
    MmsHandle handle_;
public:
    HostSceneEditSourceScope(std::shared_ptr<HostSceneEditSourceState> state,
        std::shared_ptr<SceneEditSourceProof> source, std::shared_ptr<SceneEditSourceProof> wrapped, MmsHandle id) noexcept
        : lifetime_(std::move(state)), original_(std::move(source)), wrapped_(std::move(wrapped)), handle_(id) {}
    ~HostSceneEditSourceScope() override {
        auto expected = handle_;
        lifetime_->active.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
    }
    MmsHandle Handle() const noexcept override { return handle_; }
};
class Dx9ValidationState {
    using Device = Microsoft::WRL::ComPtr<IDirect3DDevice9>;
    using Surface = Microsoft::WRL::ComPtr<IDirect3DSurface9>;
    Device device_;
    Microsoft::WRL::ComPtr<IDirect3DStateBlock9> state_;
    Surface targets_[4], depth_;
    Microsoft::WRL::ComPtr<IDirect3DVertexDeclaration9> declaration_;
    DWORD fvf_ = 0;
    D3DVIEWPORT9 viewport_{};
    unsigned targetCount_ = 0;
    bool captured_ = false, restored_ = false;
public:
    ~Dx9ValidationState() { if (captured_ && !restored_) Restore(); }
    MmsResult Capture(IDirect3DDevice9* device) noexcept {
        device_ = device;
        D3DCAPS9 caps{};
        if (FAILED(device->GetDeviceCaps(&caps)) || !caps.NumSimultaneousRTs ||
            FAILED(device->CreateStateBlock(D3DSBT_ALL, &state_)) ||
            FAILED(device->GetViewport(&viewport_)) ||
            FAILED(device->GetVertexDeclaration(&declaration_)) ||
            FAILED(device->GetFVF(&fvf_))) return MMS_E_NOT_READY;
        targetCount_ = (std::min)(4u, static_cast<unsigned>(caps.NumSimultaneousRTs));
        for (unsigned i = 0; i < targetCount_; ++i) {
            const auto result = device->GetRenderTarget(i, &targets_[i]);
            if (FAILED(result) && !(i && result == D3DERR_NOTFOUND)) return MMS_E_NOT_READY;
        }
        const auto depth = device->GetDepthStencilSurface(&depth_);
        if (FAILED(depth) && depth != D3DERR_NOTFOUND) return MMS_E_NOT_READY;
        captured_ = true;
        return MMS_OK;
    }
    MmsResult Restore() noexcept {
        if (!captured_ || restored_) return MMS_E_NOT_READY;
        restored_ = true;
        bool failed = false;
        // RT0 changes can reset the viewport. Detach incompatible callback
        // bindings first, then restore the entry viewport after the surfaces.
        failed |= FAILED(device_->SetDepthStencilSurface(nullptr));
        for (unsigned i = 1; i < targetCount_; ++i) failed |= FAILED(device_->SetRenderTarget(i, nullptr));
        failed |= FAILED(device_->SetRenderTarget(0, targets_[0].Get()));
        for (unsigned i = 1; i < targetCount_; ++i) failed |= FAILED(device_->SetRenderTarget(i, targets_[i].Get()));
        failed |= FAILED(device_->SetDepthStencilSurface(depth_.Get()));
        // ALL includes the viewport. Restore its original RT dimensions before
        // applying the block; the callback may have bound a smaller RT0.
        failed |= FAILED(state_->Apply());
        // ALL may not restore an entry NULL declaration/FVF=0. Restore that
        // binding explicitly, and retain SetFVF semantics for FVF declarations.
        failed |= FAILED(fvf_ ? device_->SetFVF(fvf_) : device_->SetVertexDeclaration(declaration_.Get()));
        failed |= FAILED(device_->SetViewport(&viewport_));
        return failed ? MMS_E_FAILED : MMS_OK;
    }
};

#if MMD_ENABLE_DX12
MmsResult ValidateSamplerSlot(uint32_t stage, uint32_t slot, const MmsDx12SamplerDefaultsV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
    if (stage > MMS_DX12_SAMPLER_STAGE_VERTEX ||
        slot >= (stage == MMS_DX12_SAMPLER_STAGE_PIXEL ? 16u : 4u)) return MMS_E_ARGUMENT;
    return MMS_OK;
}
MmsResult CopySamplerSlot(const SamplerDefaults& defaults, uint32_t stage, uint32_t slot,
                          MmsDx12SamplerDefaultsV1* out) noexcept {
    const auto& value = stage == MMS_DX12_SAMPLER_STAGE_PIXEL ? defaults.pixel[slot] : defaults.vertex[slot];
    if (!value.ready) return MMS_E_NOT_READY;
    *out = {Header<MmsDx12SamplerDefaultsV1>(), value.minFilter, value.magFilter, value.mipFilter, value.maxAnisotropy};
    return MMS_OK;
}
#endif
}

struct Manager::Impl {
    struct Instance {
        Impl* host;
        UiClient ui;
        SceneClient scene;
        StorageClient storage;
        MmsProjectEffectsProviderV1 projectEffects{};
        uint64_t projectEffectsId = 0;
        // Bound before required-service preflight; never populated from an ABI argument.
        std::string settingsManifestId;
        std::wstring displayName;
        EditClient edit;
        RefreshClient refresh{nullptr, {}};
        RenderService::Client render;
        Dx12ReadbackHost::Client readback;
        RenderImageStore::Client images;
        EvaluationStore::Client evaluation;
        MmsDx9MaterialRecordV1 dx9Record = nullptr;
        uint32_t dx9MaterialMinor = 0;
        void* dx9User = nullptr;
        MmsDx9BackgroundRecordV1 dx9Background = nullptr;
        void* dx9BackgroundUser = nullptr;
        MmsDx9ClearRecordV1 dx9Clear = nullptr;
        void* dx9ClearUser = nullptr;
        MmsDx9SceneRecordV1 dx9Scene = nullptr;
        void* dx9SceneUser = nullptr;
        bool dx9SceneFrameCapture = false;
        bool dx9SceneCarrierCapture = false;
        bool dx9FrameLifecycle = false;
        bool dx9EffectInputs = false;
        bool dx9SceneMaterialNames = false;
        bool dx9FrameActive = false;
        const MmsDx9ExportContextV1* dx9SceneContext = nullptr;
        MmsDx12ViewportRecordV1 dx12Record = nullptr, dx12Preprocess = nullptr;
        MmsDx12ViewportRecordV1 dx12FramePrepare = nullptr;
        void* dx12PreprocessUser = nullptr;
        void* dx12FramePrepareUser = nullptr;
        uint32_t dx12VideoModes = 0;
        MmsDx12ViewportRetireV1 dx12Retire = nullptr;
        void* dx12User = nullptr;
        MmsDx12ViewportRecordV1 dx12LayerProducer = nullptr;
        MmsDx12ViewportRetireV1 dx12LayerProducerRetire = nullptr;
        void* dx12LayerProducerUser = nullptr;
        int32_t dx12LayerProducerOrder = 0;
        uint64_t dx12LayerProducerGeneration = 0;
        MmsDx12ViewportCarrierV1 dx12CarrierFilter = nullptr;
        void* dx12CarrierUser = nullptr;
        MmsDx12ViewportObjectCarriersV1 dx12ObjectCarriers = nullptr;
        void* dx12ObjectCarriersUser = nullptr;
        MmsDx12MaterialSelectV1 dx12MaterialSelect = nullptr;
        void* dx12MaterialUser = nullptr;
        MmsDx12PostprocessRecordV1 dx12Postprocess = nullptr;
        MmsDx12PostprocessRetireV1 dx12PostprocessRetire = nullptr;
        void* dx12PostprocessUser = nullptr;
        int32_t dx12PostprocessOrder = 0;
        uint32_t dx12PostprocessFlags = 0, dx12PostprocessExportModes = 0, dx12PostprocessMinor = 0;
        uint64_t dx12PostprocessGeneration = 0;
        std::atomic<bool> stopping{false};
        PluginStatus status;
        MmsHostV1 table{};
        MmsPluginApiV1 api{};
        void* instance = nullptr;
        LoadedPackage code;
        HMODULE internalModule = nullptr;
        bool started = false, stopFailed = false, stopSucceeded = false;
        bool trustedHostBridge = false;
        // Last device notification this plugin was given. RecordDevice* never
        // touches these; only FlushDeviceEvents advances a cursor, right before
        // the matching onEvent call, so an exception still counts as attempted.
        uint64_t deviceLossEpoch = 0, deviceRestoredGeneration = 0;
        std::vector<std::string> dependencies;
        ~Instance() { if (readback.owner) Dx12ReadbackHost::Get().Retire(readback); }
    };
    struct Task {
        Instance* owner;
        MmsHandle handle;
        void (MMS_CALL *run)(void*);
        void (MMS_CALL *cancelled)(void*);
        void* context;
        bool cancel = false, running = false;
        const RefreshClient* refreshCause = nullptr;
    };
    static constexpr uint64_t kSupportedEventMask = (1ull << 17) - 2ull;
    static constexpr uint32_t kMaxEventSubsPerPlugin = 64u;
    static constexpr uint32_t kMaxBudgetedTasksPerPlugin = 64u;
    static constexpr uint64_t kMaxBudgetedTaskBytesPerPlugin = 64ull * 1024ull * 1024ull;
    static constexpr uint32_t kMaxBudgetedWorkers = 2u;
    static constexpr uint32_t kMaxCanvasesPerPlugin = 32u;
    static constexpr uint32_t kMaxCanvasDim = 4096u;
    static constexpr uint64_t kMaxCanvasBytesPerPlugin = 64ull * 1024ull * 1024ull;
    static constexpr uint32_t kMaxCanvasClipDepth = 32u;
    struct UiCanvas {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        uint32_t width = 0, height = 0, dpi = 96;
        std::vector<uint8_t> pixels;
        std::vector<MmsUiCanvasRectV1> clips;
        uint32_t activeLeases = 0;
    };
    struct CanvasLease {
        Instance* owner = nullptr;
        MmsHandle canvas = 0;
    };
    std::map<MmsHandle, std::shared_ptr<UiCanvas>> uiCanvases;
    std::map<MmsHandle, CanvasLease> canvasLeases;
    MmsHandle nextUiCanvas = 1;
    MmsHandle nextCanvasLease = 1;
    static constexpr uint32_t kMaxTopologyMapsPerPlugin = 64u;
    static constexpr uint32_t kMaxTopologyEntriesPerMap = 65536u;
    static constexpr uint32_t kMaxSchemasPerPlugin = 64u;
    static constexpr uint64_t kMaxSchemaBlockBytes = 32ull * 1024ull * 1024ull;
    struct MmsIdLess {
        bool operator()(const MmsId& a, const MmsId& b) const noexcept {
            return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo;
        }
    };
    struct TopologyMapRecord {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        MmsObjectRef object{};
        uint64_t revision = 1;
        uint32_t domainMask = 0;
        uint32_t activeLeases = 0;
        std::vector<MmsTopologyEntryV1> entries;
        std::map<MmsId, size_t, MmsIdLess> byGenerated;
    };
    struct TopologyLease {
        Instance* owner = nullptr;
        MmsHandle map = 0;
        std::vector<MmsTopologyEntryV1> entries;
    };
    struct SchemaRecord {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        std::string schemaId;
        uint32_t version = 0, flags = 0;
        uint64_t maxBytes = 0;
    };
    struct DataBlockKey {
        uint64_t lo = 0, hi = 0, gen = 0;
        std::string schemaId;
        bool operator<(const DataBlockKey& o) const noexcept {
            if (hi != o.hi) return hi < o.hi;
            if (lo != o.lo) return lo < o.lo;
            if (gen != o.gen) return gen < o.gen;
            return schemaId < o.schemaId;
        }
    };
    struct DataBlockRecord {
        std::string schemaId, ownerPlugin;
        MmsObjectRef target{};
        uint32_t version = 0, flags = 0;
        uint64_t revision = 1;
        std::vector<uint8_t> payload;
    };
    struct DataBlockLease {
        Instance* owner = nullptr;
        std::string schemaId, ownerPlugin;
        std::vector<uint8_t> bytes;
    };
    std::map<MmsHandle, std::shared_ptr<TopologyMapRecord>> topologyMaps;
    std::map<MmsHandle, std::shared_ptr<TopologyLease>> topologyLeases;
    MmsHandle nextTopologyMap = 1, nextTopologyLease = 1;
    std::map<std::string, SchemaRecord> dataSchemas;
    std::map<DataBlockKey, DataBlockRecord> dataBlocks;
    std::map<MmsHandle, std::shared_ptr<DataBlockLease>> dataBlockLeases;
    MmsHandle nextDataSchema = 1, nextDataLease = 1;
    static constexpr uint32_t kMaxFormatProvidersPerPlugin = 32u;
    static constexpr uint32_t kFormatCapsMask = MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_PREVIEW | MMS_FORMAT_CAP_CONVERT | MMS_FORMAT_CAP_EXPORT;
    static constexpr uint32_t kMaxDeformersPerPlugin = 32u;
    static constexpr uint32_t kMaxDeformerVertices = 2u * 1024u * 1024u;
    static constexpr uint32_t kMaxAnimLayersPerPlugin = 64u;
    static constexpr uint32_t kMaxClipsPerLayer = 256u;
    static constexpr uint32_t kMaxParamTracksPerPlugin = 128u;
    static constexpr uint32_t kMaxParamKeysPerTrack = 65536u;
    struct FormatProviderRecord {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        std::string formatId, ownerPlugin, displayName, extensions;
        uint32_t capabilities = 0;
        int32_t priority = 0;
        void* context = nullptr;
        MmsResult (MMS_CALL *probe)(void*, MmsString, MmsFormatProbeResultV1*) = nullptr;
        MmsResult (MMS_CALL *prepare)(void*, MmsString, uint32_t, MmsHandle*) = nullptr;
        MmsResult (MMS_CALL *commit)(void*, MmsHandle) = nullptr;
        void (MMS_CALL *cancel)(void*, MmsHandle) = nullptr;
    };
    struct FormatEnumLease {
        Instance* owner = nullptr;
        std::deque<std::string> strings;
        std::vector<MmsFormatInfoV1> infos;
    };
    struct DeformerRecord {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        std::string deformerId;
        uint32_t stage = 0;
        int32_t order = 0;
        uint32_t flags = 0;
        void* context = nullptr;
        MmsResult (MMS_CALL *evaluate)(void*, const MmsDeformerEvalInputV1*, MmsDeformerEvalOutputV1*) = nullptr;
        MmsResult (MMS_CALL *evaluateGpuDx12)(void*, const MmsDx12DeformerFrameV1*) = nullptr;
    };
    std::map<std::string, FormatProviderRecord> formatProviders;
    std::map<MmsHandle, std::shared_ptr<FormatEnumLease>> formatLeases;
    MmsHandle nextFormatProvider = 1, nextFormatLease = 1;
    std::map<std::string, DeformerRecord> computeDeformers;
    MmsHandle nextComputeDeformer = 1;
    struct AnimClipRecord {
        MmsHandle handle = 0;
        std::string clipId;
        int32_t startFrame = 0, endFrame = 0, sourceStartFrame = 0;
        float speed = 1.0f, weight = 1.0f;
    };
    struct AnimLayerRecord {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        std::string layerId, ownerPlugin;
        MmsObjectRef target{};
        uint32_t blendMode = MMS_LAYER_BLEND_OVERRIDE;
        int32_t order = 0;
        float weight = 1.0f;
        uint32_t muted = 0;
        uint64_t revision = 1;
        std::vector<AnimClipRecord> clips;
    };
    struct AnimLayerEnumLease {
        Instance* owner = nullptr;
        std::deque<std::string> strings;
        std::vector<MmsAnimationLayerInfoV1> infos;
    };
    struct ParamTrackRecord {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        std::string trackId;
        MmsObjectRef target{};
        MmsHandle layerHandle = 0;
        uint32_t components = 1;
        double defaultValues[4]{};
        uint64_t revision = 1;
        std::vector<MmsParamKeyV1> keys;
    };
    std::map<MmsHandle, AnimLayerRecord> animLayers;
    std::map<MmsHandle, std::shared_ptr<AnimLayerEnumLease>> animLayerLeases;
    MmsHandle nextAnimLayer = 1, nextAnimClip = 1, nextAnimLayerLease = 1;
    std::map<MmsHandle, ParamTrackRecord> paramTracks;
    MmsHandle nextParamTrack = 1;
    struct EventSub {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        uint64_t eventMask = 0;
        void* context = nullptr;
        void (MMS_CALL *onEvent)(void*, const MmsEventV1*) = nullptr;
        uint64_t delivered = 0, dropped = 0, lastSequence = 0;
        bool active = true;
    };
    struct BudgetedTask {
        Instance* owner = nullptr;
        MmsHandle handle = 0;
        uint32_t kind = 0, priority = 0;
        uint64_t estimatedBytes = 0, coalesceKey = 0;
        void* context = nullptr;
        MmsResult (MMS_CALL *run)(void*) = nullptr;
        void (MMS_CALL *onCancel)(void*) = nullptr;
        void (MMS_CALL *destroy)(void*) = nullptr;
        uint32_t status = MMS_TASK_PENDING;
        MmsResult result = MMS_OK;
        bool cancelRequested = false, destroyed = false;
    };
    std::map<MmsHandle, std::shared_ptr<EventSub>> eventSubs;
    MmsHandle nextEventSub = 1;
    std::mutex budgetedMutex;
    std::condition_variable budgetedCv;
    std::map<MmsHandle, std::shared_ptr<BudgetedTask>> budgetedTasks;
    MmsHandle nextBudgetedTask = 1;
    std::vector<std::thread> budgetedWorkers;
    bool budgetedWorkersStopping = false;
    DWORD thread = GetCurrentThreadId();
    std::shared_ptr<HostSceneEditSourceState> sceneEditSources = ChargedSceneEditSource<HostSceneEditSourceState>(thread);
    fs::path userRoot;
    Log log;
    std::function<void()> hostUiChanged;
    bool uiRegistryChanged = false;
    bool layoutChanged = false;
    uint64_t layoutRevision = 0;
    PropertyNotificationQueue pendingPropertyChanges;
    UiRegistry registry;
    RenderService render;
#if !MMD_ORIGINAL_PROFILE
    physics_simulation::Capture captureSimulation;
#endif
    Instance* dx12Pass = nullptr;
    Instance* dx12Preview = nullptr;
    struct VideoExport {
        Instance* owner = nullptr;
        uint64_t previewGeneration = 0;
        uint64_t generation = 0;
        uint32_t mode = 0;
        bool called = false;
        std::vector<Instance*> postprocess;
    } dx12Video;
    struct ViewportCallback {
        const Instance* client = nullptr;
        const MmsDx12ViewportFrameV1* frame = nullptr;
        const MmsDx12EffectClocksV1* clocks = nullptr;
        const Dx12SceneTargetSink* targets = nullptr;
        const MmsSpan* styles = nullptr;
        const MmsSpan* materialShadows = nullptr;
        const MmsDx12SceneTargetsV1* outputs = nullptr;
        const MmsSpan* postprocessImages = nullptr;
        const MmsDx12VideoSampleInfoV1* video = nullptr;
    } dx12Callback;
    std::function<bool(bool)> dx12ViewportProjectChanged;
    const SamplerDefaults* samplerSnapshot = nullptr;
    std::function<MmsResult(bool)> setViewportBackend;
    HWND dx12EditorWindow = nullptr;
    Instance* dx12EditorOwner = nullptr;
    std::function<bool()> dx12MaterialRedraw;
    bool selectingDx12Material = false;
    bool dispatchingDx12Postprocess = false;
    std::vector<Instance*> dx12PostprocessClients;
    std::vector<Instance*> dx12LayerProducerClients;
    std::vector<MmsDx12FrameLayerV1> dx12FrameLayers;
    static MmsResult SetDx12MaterialSelector(void* context, MmsDx12MaterialSelectV1 select,
                                            void* user) {
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        if (host.selectingDx12Material || host.dispatchingDx12Postprocess) return MMS_E_BUSY;
        client.dx12MaterialSelect = select;
        client.dx12MaterialUser = select ? user : nullptr;
        return MMS_OK;
    }

    RenderImageStore images;
    UiPreferencesFile preferences;
    MmsResult preferencesError = MMS_OK;
    std::unique_ptr<system_settings::Store> globalSettings;
    StorageStore storage;
    std::shared_ptr<SceneStore> scene;
    std::shared_ptr<EvaluationStore> evaluations;
    NativeLoader loader;
    std::vector<std::unique_ptr<Instance>> instances;
#if !MMD_ORIGINAL_PROFILE
    // The independent bake worker leases evaluation data owned by these clients.
    physics_simulation::Store simulation;
#endif
    struct EditBridge final : EditHost {
        Impl& manager;
        EditHost& target;
        EditBridge(Impl& m, EditHost& h) : manager(m), target(h) {}
        void AttachStore(EditStore* s) override { target.AttachStore(s); }
        void DetachStore(EditStore* s) noexcept override { target.DetachStore(s); }
        MmsResult Revision(uint64_t& r) override { return target.Revision(r); }
        MmsResult Enter() override {
            manager.forwardingEdit = true;
            struct Reset { bool& value; ~Reset() { value = false; } } reset{manager.forwardingEdit};
            return target.Enter();
        }
        void Leave() noexcept override { target.Leave(); }
        MmsResult Reserve(std::shared_ptr<const EditRecord> r, std::unique_ptr<EditPublication>& p) override {
            return target.Reserve(std::move(r), p);
        }
        MmsResult History(bool redo) override {
            manager.forwardingEdit = true;
            struct Reset { bool& value; ~Reset() { value = false; } } reset{manager.forwardingEdit};
            return target.History(redo);
        }
        MmsResult WithParticipantCallback(MmsResult (*callback)(void*), void* context) override {
            return manager.registry.WithReadOnlyCallback(callback, context);
        }
        void Poison() noexcept override { target.Poison(); }
    };
    // Destroy the store before its forwarding host, clients and storage.
    std::unique_ptr<EditBridge> editHost;
    std::unique_ptr<EditStore> edits;
    Instance* runningEditTask = nullptr;
    Instance* settingsStartupOwner = nullptr;
    bool settingsTeardown = false;
    Instance* editCallOwner = nullptr;
    struct StageGrant {
        Instance* owner;
        MmsHandle transaction;
        PropertyStageToken* token;
        const PropertyStageFrame* frame;
    };
    StageGrant* stageGrant = nullptr;
    struct InputRequest {
        Instance* owner;
        MmsHandle transaction;
        std::shared_ptr<const std::atomic<bool>> intent;
    };
    InputRequest* inputRequest = nullptr;
    bool forwardingEdit = false, loadAttempted = false, notifyingEdit = false;
    std::function<void()> editPublished;
    std::function<MmsResult(MmsObjectRef)> removeSceneAccessory;
    std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importSceneAccessory;
    std::function<MmsResult(MmsObjectRef)> removeSceneModel;
    std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importSceneModel;
    std::function<MmsResult(const MmsAccessoryAttachmentEditV1&)> setSceneAccessoryAttachment;
    std::function<MmsResult(const MmsAccessoryAttachmentBatchEditV1&,
        const std::shared_ptr<SceneEditSourceProof>&)> setSceneAccessoryAttachments;
    std::vector<PluginStatus> failed;
    std::mutex mutex;
    std::map<MmsHandle, std::shared_ptr<Task>> tasks;
    uint64_t nextTask = 1, sequence = 1;
    HWND wake = nullptr;
    bool closing = false, draining = false, sending = false;
    unsigned active = 0;
    bool dx9ValidationActive = false;
    std::function<MmsResult(MmsDx9ValidationContextV1&)> dx9ValidationProvider;
    // Device state notification bookkeeping. Recording only updates these
    // scalars; FlushDeviceEvents is the sole dispatcher. lossEpoch identifies one
    // accepted loss so each instance is notified once, while revision abandons a
    // batch whose remaining notifications went stale.
    uint64_t latestLossGeneration = 0, lossEpoch = 0, currentGeneration = 0;
    uint64_t deviceEventRevision = 0;
    bool deviceLost = false, deviceEventsPending = false;
    static constexpr UINT kDrain = WM_APP + 1;
    static constexpr UINT kRefreshDrain = WM_APP + 2;
    static constexpr UINT_PTR kTaskRetry = 0x4d4d5371;
    static constexpr UINT_PTR kRefreshRetry = 0x4d4d5372;
    std::function<bool()> refreshGuard;

    Impl(fs::path user, Log output, std::function<void()> changed, bool fallback, std::shared_ptr<SceneStore> sceneStore, bool unifiedSettings,
        std::shared_ptr<EvaluationStore> evaluationStore, fs::path globalSettingsPath):
        userRoot(std::move(user)), log(std::move(output)), hostUiChanged(std::move(changed)),
        registry([this] { uiRegistryChanged = true; if (hostUiChanged) hostUiChanged(); },
            [this](UiClient& client, MmsResult result) { if (result) for (const auto& i : instances)
                if (&i->ui == &client) { CancelFailedEdit(*i); break; } }),
        preferences(userRoot / L"ui-layout.json", unifiedSettings),
        globalSettings(globalSettingsPath.is_absolute()
            ? std::make_unique<system_settings::Store>(std::move(globalSettingsPath)) : nullptr),
        scene(std::move(sceneStore)), evaluations(std::move(evaluationStore)), loader(fallback) {
        WNDCLASSW wc{}; wc.hInstance = GetModuleHandleW(nullptr); wc.lpfnWndProc = Window; wc.lpszClassName = L"MMS.PluginAbi.Dispatch.V1";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) throw std::runtime_error("plugin dispatcher class");
        wake = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
        if (!wake) throw std::runtime_error("plugin dispatcher window");
        registry.SetLayoutChanged([this](uint64_t revision) { layoutChanged = true; layoutRevision = revision; });
        registry.Refresh().SetWake([this] { return PostMessageW(wake, kRefreshDrain, 0, 0) != FALSE; });
        registry.SetPropertyStageBridge([this](UiClient& client, MmsHandle transaction,
            const std::shared_ptr<PropertyRecord>& record, MmsObjectRef target, const MmsValue& value) {
            return StageProperty(client, transaction, record, target, value);
        });
        registry.SetPropertyInputBridges([this](UiClient& client, uint64_t& revision) {
            return InputReadRevision(client, revision);
        }, [this](UiClient& client, const PropertyInputSnapshot& snapshot, const MmsValue& value) {
            return InputEdit(client, snapshot, value);
        });
        // The manager's edit bridge reserves and publishes its own deferred
        // property event. Do not also install the registry's optional direct
        // observer, which would deliver the same successful edit twice.
    }
    void StopBudgetedWorkers() noexcept {
        {
            std::lock_guard<std::mutex> lock(budgetedMutex);
            budgetedWorkersStopping = true;
        }
        budgetedCv.notify_all();
        for (auto& w : budgetedWorkers) {
            if (w.joinable()) w.join();
        }
        budgetedWorkers.clear();
    }
    void EnsureBudgetedWorkersLocked() {
        if (!budgetedWorkers.empty() || budgetedWorkersStopping) return;
        for (uint32_t n = 0; n < kMaxBudgetedWorkers; ++n) {
            budgetedWorkers.emplace_back([this] {
                for (;;) {
                    std::shared_ptr<BudgetedTask> task;
                    bool cancel = false;
                    {
                        std::unique_lock<std::mutex> lock(budgetedMutex);
                        budgetedCv.wait(lock, [&] {
                            if (budgetedWorkersStopping) return true;
                            for (const auto& [h, t] : budgetedTasks) {
                                if (t->kind == MMS_TASK_WORKER && t->status == MMS_TASK_PENDING) return true;
                            }
                            return false;
                        });
                        for (const auto& [h, t] : budgetedTasks) {
                            if (t->kind == MMS_TASK_WORKER && t->status == MMS_TASK_PENDING) {
                                task = t;
                                break;
                            }
                        }
                        if (!task) {
                            if (budgetedWorkersStopping) return;
                            continue;
                        }
                        cancel = task->cancelRequested || (task->owner && task->owner->stopping.load());
                        task->status = MMS_TASK_RUNNING;
                    }
                    MmsResult r = MMS_OK;
                    if (cancel) {
                        if (task->onCancel) Boundary([&] { task->onCancel(task->context); return MMS_OK; });
                        r = MMS_E_CANCELLED;
                    } else {
                        r = Boundary([&] { return task->run(task->context); });
                    }
                    {
                        std::lock_guard<std::mutex> lock(budgetedMutex);
                        task->result = r;
                        task->status = cancel ? MMS_TASK_CANCELLED : (r == MMS_OK ? MMS_TASK_COMPLETED : MMS_TASK_FAILED);
                    }
                    budgetedCv.notify_all();
                }
            });
        }
    }
    MmsEventSubscriptionApiV1 EventApi(Instance& client) {
        MmsEventSubscriptionApiV1 api{}; api.h = Header<MmsEventSubscriptionApiV1>(); api.context = &client;
        api.getCapabilities = [](void* p, MmsEventCapabilitiesV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!out || out->h.size < sizeof(MmsEventCapabilitiesV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                *out = {Header<MmsEventCapabilitiesV1>(), kSupportedEventMask, kMaxEventSubsPerPlugin, 0u, 0u, 0u};
                return MMS_OK;
            });
        };
        api.subscribe = [](void* p, const MmsEventSubscriptionDescV1* desc, MmsHandle* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (host.registry.InCallback()) return MMS_E_BUSY;
                if (!desc || !out || desc->h.size != sizeof(*desc) || desc->flags || desc->reserved ||
                    !desc->eventMask || (desc->eventMask & ~kSupportedEventMask) || !desc->onEvent) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                uint32_t count = 0;
                for (const auto& [h, s] : host.eventSubs) if (s->owner == &i && s->active) ++count;
                if (count >= kMaxEventSubsPerPlugin) return MMS_E_BUSY;
                const MmsHandle handle = host.nextEventSub++;
                auto sub = std::make_shared<EventSub>();
                sub->owner = &i; sub->handle = handle; sub->eventMask = desc->eventMask;
                sub->context = desc->context; sub->onEvent = desc->onEvent; sub->active = true;
                host.eventSubs.emplace(handle, std::move(sub));
                *out = handle;
                return MMS_OK;
            });
        };
        api.unsubscribe = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.registry.InCallback()) return MMS_E_BUSY;
                auto it = host.eventSubs.find(handle);
                if (it == host.eventSubs.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                it->second->active = false;
                host.eventSubs.erase(it);
                return MMS_OK;
            });
        };
        api.query = [](void* p, MmsHandle handle, MmsEventSubscriptionStateV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!out || out->h.size < sizeof(MmsEventSubscriptionStateV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                auto it = host.eventSubs.find(handle);
                if (it == host.eventSubs.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                const auto& s = *it->second;
                *out = {Header<MmsEventSubscriptionStateV1>(), s.handle, s.eventMask, s.delivered, s.dropped, s.lastSequence, s.active ? 1u : 0u, 0u};
                return MMS_OK;
            });
        };
        return api;
    }
    MmsTaskApiV1 TaskApi(Instance& client) {
        MmsTaskApiV1 api{}; api.h = Header<MmsTaskApiV1>(); api.context = &client;
        api.getCapabilities = [](void* p, MmsTaskCapabilitiesV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!out || out->h.size < sizeof(MmsTaskCapabilitiesV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                *out = {Header<MmsTaskCapabilitiesV1>(), MMS_TASK_UI | MMS_TASK_WORKER, kMaxBudgetedTasksPerPlugin,
                    kMaxBudgetedTaskBytesPerPlugin, kMaxBudgetedWorkers, 0u};
                return MMS_OK;
            });
        };
        api.submit = [](void* p, const MmsTaskDescV1* desc, MmsHandle* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!desc || !out || desc->h.size != sizeof(*desc) || !desc->run ||
                    (desc->kind != MMS_TASK_UI && desc->kind != MMS_TASK_WORKER)) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                std::lock_guard<std::mutex> lock(host.budgetedMutex);
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                uint32_t activeCount = 0;
                uint64_t activeBytes = 0;
                for (const auto& [h, t] : host.budgetedTasks) {
                    if (t->owner == &i && (t->status == MMS_TASK_PENDING || t->status == MMS_TASK_RUNNING)) {
                        ++activeCount;
                        activeBytes += t->estimatedBytes;
                    }
                }
                if (activeCount >= kMaxBudgetedTasksPerPlugin) return MMS_E_BUSY;
                if (desc->estimatedBytes > kMaxBudgetedTaskBytesPerPlugin ||
                    activeBytes > kMaxBudgetedTaskBytesPerPlugin - desc->estimatedBytes) return MMS_E_MEMORY;
                if (desc->coalesceKey) {
                    for (auto& [h, t] : host.budgetedTasks) {
                        if (t->owner == &i && t->kind == desc->kind && t->coalesceKey == desc->coalesceKey &&
                            t->status == MMS_TASK_PENDING) {
                            t->cancelRequested = true;
                        }
                    }
                }
                const MmsHandle handle = host.nextBudgetedTask++;
                auto task = std::make_shared<BudgetedTask>();
                task->owner = &i; task->handle = handle; task->kind = desc->kind; task->priority = desc->priority;
                task->estimatedBytes = desc->estimatedBytes; task->coalesceKey = desc->coalesceKey;
                task->context = desc->context; task->run = desc->run; task->onCancel = desc->onCancel; task->destroy = desc->destroy;
                host.budgetedTasks.emplace(handle, task);
                if (desc->kind == MMS_TASK_UI) {
                    if (!PostMessageW(host.wake, kDrain, 0, 0)) {
                        host.budgetedTasks.erase(handle);
                        return MMS_E_FAILED;
                    }
                } else {
                    host.EnsureBudgetedWorkersLocked();
                    host.budgetedCv.notify_one();
                }
                *out = handle;
                return MMS_OK;
            });
        };
        api.query = [](void* p, MmsHandle handle, MmsTaskStateV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (!out || out->h.size < sizeof(MmsTaskStateV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                std::lock_guard<std::mutex> lock(host.budgetedMutex);
                auto it = host.budgetedTasks.find(handle);
                if (it == host.budgetedTasks.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                const auto& t = *it->second;
                *out = {Header<MmsTaskStateV1>(), t.handle, t.kind, t.status, t.result, 0u, t.estimatedBytes};
                return MMS_OK;
            });
        };
        api.cancel = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                std::lock_guard<std::mutex> lock(host.budgetedMutex);
                auto it = host.budgetedTasks.find(handle);
                if (it == host.budgetedTasks.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                auto& t = *it->second;
                if (t.status == MMS_TASK_RUNNING) return MMS_E_BUSY;
                if (t.status != MMS_TASK_PENDING) return MMS_E_STALE;
                t.cancelRequested = true;
                if (t.kind == MMS_TASK_UI) PostMessageW(host.wake, kDrain, 0, 0);
                else host.budgetedCv.notify_all();
                return MMS_OK;
            });
        };
        api.release = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                std::shared_ptr<BudgetedTask> task;
                {
                    std::lock_guard<std::mutex> lock(host.budgetedMutex);
                    auto it = host.budgetedTasks.find(handle);
                    if (it == host.budgetedTasks.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                    if (it->second->status == MMS_TASK_PENDING || it->second->status == MMS_TASK_RUNNING) return MMS_E_BUSY;
                    task = std::move(it->second);
                    host.budgetedTasks.erase(it);
                }
                if (task && task->destroy && !task->destroyed) {
                    task->destroyed = true;
                    Boundary([&] { task->destroy(task->context); return MMS_OK; });
                }
                return MMS_OK;
            });
        };
        return api;
    }
    static uint32_t PackSysColorRgba(int index) noexcept {
        const COLORREF c = GetSysColor(index);
        return uint32_t(GetRValue(c)) | (uint32_t(GetGValue(c)) << 8) | (uint32_t(GetBValue(c)) << 16) | 0xFF000000u;
    }
    static uint32_t QuerySystemDpi() noexcept {
        HDC dc = GetDC(nullptr);
        if (!dc) return 96u;
        const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
        return dpi > 0 ? uint32_t(dpi) : 96u;
    }
    MmsUiStyleApiV1 StyleApi(Instance& client) {
        MmsUiStyleApiV1 api{}; api.h = Header<MmsUiStyleApiV1>(); api.context = &client;
        api.getMetrics = [](void* p, MmsUiStyleMetricsV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!out || out->h.size < sizeof(MmsUiStyleMetricsV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                const uint32_t dpi = QuerySystemDpi();
                const uint32_t scale = uint32_t(MulDiv(int(dpi), 100, 96));
                *out = {Header<MmsUiStyleMetricsV1>(), dpi, scale, 9.0f, 22.0f, 8.0f, 6.0f, 1.0f, 1.0f};
                return MMS_OK;
            });
        };
        api.getPalette = [](void* p, MmsUiPaletteV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!out || out->h.size < sizeof(MmsUiPaletteV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                *out = {Header<MmsUiPaletteV1>(),
                    PackSysColorRgba(COLOR_WINDOW), PackSysColorRgba(COLOR_3DFACE),
                    PackSysColorRgba(COLOR_WINDOW), PackSysColorRgba(COLOR_WINDOWTEXT),
                    PackSysColorRgba(COLOR_GRAYTEXT), PackSysColorRgba(COLOR_HIGHLIGHT),
                    PackSysColorRgba(COLOR_HIGHLIGHTTEXT), PackSysColorRgba(COLOR_ACTIVEBORDER),
                    PackSysColorRgba(COLOR_HOTLIGHT), PackSysColorRgba(COLOR_GRAYTEXT)};
                return MMS_OK;
            });
        };
        api.dipToPx = [](void* p, float dip, float* outPx) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outPx || !std::isfinite(dip)) return MMS_E_ARGUMENT;
                *outPx = dip * (float(QuerySystemDpi()) / 96.0f);
                return MMS_OK;
            });
        };
        api.pxToDip = [](void* p, float px, float* outDip) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outDip || !std::isfinite(px)) return MMS_E_ARGUMENT;
                *outDip = px * (96.0f / float(QuerySystemDpi()));
                return MMS_OK;
            });
        };
        return api;
    }
    static void EffectiveCanvasClip(const UiCanvas& c, int& x0, int& y0, int& x1, int& y1) noexcept {
        x0 = 0; y0 = 0; x1 = int(c.width); y1 = int(c.height);
        for (const auto& r : c.clips) {
            const int rx0 = int(std::floor(r.x));
            const int ry0 = int(std::floor(r.y));
            const int rx1 = int(std::ceil(r.x + r.width));
            const int ry1 = int(std::ceil(r.y + r.height));
            x0 = (std::max)(x0, rx0); y0 = (std::max)(y0, ry0);
            x1 = (std::min)(x1, rx1); y1 = (std::min)(y1, ry1);
        }
        if (x1 < x0) x1 = x0;
        if (y1 < y0) y1 = y0;
    }
    static void BlendBgra(uint8_t* dst, uint32_t rgba) noexcept {
        const uint32_t sr = rgba & 0xFFu;
        const uint32_t sg = (rgba >> 8) & 0xFFu;
        const uint32_t sb = (rgba >> 16) & 0xFFu;
        const uint32_t sa = (rgba >> 24) & 0xFFu;
        if (sa == 0u) return;
        if (sa == 255u) {
            dst[0] = uint8_t(sb); dst[1] = uint8_t(sg); dst[2] = uint8_t(sr); dst[3] = 255u;
            return;
        }
        const uint32_t inv = 255u - sa;
        dst[0] = uint8_t((sb * sa + uint32_t(dst[0]) * inv + 127u) / 255u);
        dst[1] = uint8_t((sg * sa + uint32_t(dst[1]) * inv + 127u) / 255u);
        dst[2] = uint8_t((sr * sa + uint32_t(dst[2]) * inv + 127u) / 255u);
        dst[3] = uint8_t(sa + (uint32_t(dst[3]) * inv + 127u) / 255u);
    }
    static void FillCanvasRect(UiCanvas& c, const MmsUiCanvasRectV1& r, uint32_t rgba) noexcept {
        int cx0, cy0, cx1, cy1;
        EffectiveCanvasClip(c, cx0, cy0, cx1, cy1);
        const int x0 = (std::max)(cx0, int(std::floor(r.x)));
        const int y0 = (std::max)(cy0, int(std::floor(r.y)));
        const int x1 = (std::min)(cx1, int(std::ceil(r.x + r.width)));
        const int y1 = (std::min)(cy1, int(std::ceil(r.y + r.height)));
        if (x0 >= x1 || y0 >= y1) return;
        const size_t stride = size_t(c.width) * 4u;
        for (int y = y0; y < y1; ++y) {
            uint8_t* row = c.pixels.data() + size_t(y) * stride;
            for (int x = x0; x < x1; ++x) BlendBgra(row + size_t(x) * 4u, rgba);
        }
    }
    MmsUiCanvasApiV1 CanvasApi(Instance& client) {
        MmsUiCanvasApiV1 api{}; api.h = Header<MmsUiCanvasApiV1>(); api.context = &client;
        api.create = [](void* p, const MmsUiCanvasDescV1* desc, MmsHandle* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || !out || desc->h.size != sizeof(*desc) || desc->flags ||
                    !desc->width || !desc->height || desc->width > kMaxCanvasDim || desc->height > kMaxCanvasDim ||
                    (desc->dpi && (desc->dpi < 48u || desc->dpi > 960u))) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                uint32_t count = 0; uint64_t bytes = 0;
                for (const auto& [h, c] : host.uiCanvases) if (c->owner == &i) { ++count; bytes += c->pixels.size(); }
                const uint64_t need = uint64_t(desc->width) * uint64_t(desc->height) * 4ull;
                if (count >= kMaxCanvasesPerPlugin) return MMS_E_BUSY;
                if (need > kMaxCanvasBytesPerPlugin || bytes > kMaxCanvasBytesPerPlugin - need) return MMS_E_MEMORY;
                const MmsHandle handle = host.nextUiCanvas++;
                auto canvas = std::make_shared<UiCanvas>();
                canvas->owner = &i; canvas->handle = handle;
                canvas->width = desc->width; canvas->height = desc->height;
                canvas->dpi = desc->dpi ? desc->dpi : QuerySystemDpi();
                canvas->pixels.assign(size_t(need), 0u);
                host.uiCanvases.emplace(handle, std::move(canvas));
                *out = handle;
                return MMS_OK;
            });
        };
        api.destroy = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                if (it->second->activeLeases) return MMS_E_BUSY;
                host.uiCanvases.erase(it);
                return MMS_OK;
            });
        };
        api.clear = [](void* p, MmsHandle handle, uint32_t rgba) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                auto& c = *it->second;
                const uint8_t b = uint8_t((rgba >> 16) & 0xFFu), g = uint8_t((rgba >> 8) & 0xFFu),
                    r = uint8_t(rgba & 0xFFu), a = uint8_t((rgba >> 24) & 0xFFu);
                for (size_t off = 0; off < c.pixels.size(); off += 4u) {
                    c.pixels[off] = b; c.pixels[off + 1] = g; c.pixels[off + 2] = r; c.pixels[off + 3] = a;
                }
                return MMS_OK;
            });
        };
        api.fillRect = [](void* p, MmsHandle handle, const MmsUiCanvasRectV1* rect, uint32_t rgba) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!rect || !std::isfinite(rect->x) || !std::isfinite(rect->y) || !std::isfinite(rect->width) ||
                    !std::isfinite(rect->height) || rect->width < 0.0f || rect->height < 0.0f) return MMS_E_ARGUMENT;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                FillCanvasRect(*it->second, *rect, rgba);
                return MMS_OK;
            });
        };
        api.strokeRect = [](void* p, MmsHandle handle, const MmsUiCanvasRectV1* rect, float thickness, uint32_t rgba) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!rect || !std::isfinite(rect->x) || !std::isfinite(rect->y) || !std::isfinite(rect->width) ||
                    !std::isfinite(rect->height) || rect->width < 0.0f || rect->height < 0.0f ||
                    !std::isfinite(thickness) || thickness <= 0.0f) return MMS_E_ARGUMENT;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                auto& c = *it->second;
                const float t = (std::min)(thickness, (std::min)(rect->width, rect->height));
                FillCanvasRect(c, {rect->x, rect->y, rect->width, t}, rgba);
                if (rect->height > t) FillCanvasRect(c, {rect->x, rect->y + rect->height - t, rect->width, t}, rgba);
                const float innerH = rect->height - 2.0f * t;
                if (innerH > 0.0f) {
                    FillCanvasRect(c, {rect->x, rect->y + t, t, innerH}, rgba);
                    if (rect->width > t) FillCanvasRect(c, {rect->x + rect->width - t, rect->y + t, t, innerH}, rgba);
                }
                return MMS_OK;
            });
        };
        api.drawLine = [](void* p, MmsHandle handle, float fx0, float fy0, float fx1, float fy1, uint32_t rgba) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!std::isfinite(fx0) || !std::isfinite(fy0) || !std::isfinite(fx1) || !std::isfinite(fy1)) return MMS_E_ARGUMENT;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                auto& c = *it->second;
                int cx0, cy0, cx1, cy1;
                EffectiveCanvasClip(c, cx0, cy0, cx1, cy1);
                int x0 = int(std::lround(fx0)), y0 = int(std::lround(fy0));
                const int x1 = int(std::lround(fx1)), y1 = int(std::lround(fy1));
                const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
                const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
                int err = dx + dy;
                const size_t stride = size_t(c.width) * 4u;
                for (int steps = 0; steps <= int(kMaxCanvasDim) * 4; ++steps) {
                    if (x0 >= cx0 && x0 < cx1 && y0 >= cy0 && y0 < cy1) {
                        BlendBgra(c.pixels.data() + size_t(y0) * stride + size_t(x0) * 4u, rgba);
                    }
                    if (x0 == x1 && y0 == y1) break;
                    const int e2 = 2 * err;
                    if (e2 >= dy) { err += dy; x0 += sx; }
                    if (e2 <= dx) { err += dx; y0 += sy; }
                }
                return MMS_OK;
            });
        };
        api.pushClip = [](void* p, MmsHandle handle, const MmsUiCanvasRectV1* rect) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!rect || !std::isfinite(rect->x) || !std::isfinite(rect->y) || !std::isfinite(rect->width) ||
                    !std::isfinite(rect->height) || rect->width < 0.0f || rect->height < 0.0f) return MMS_E_ARGUMENT;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                if (it->second->clips.size() >= kMaxCanvasClipDepth) return MMS_E_BUSY;
                it->second->clips.push_back(*rect);
                return MMS_OK;
            });
        };
        api.popClip = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                if (it->second->clips.empty()) return MMS_E_STALE;
                it->second->clips.pop_back();
                return MMS_OK;
            });
        };
        api.hitTestRect = [](void* p, MmsHandle handle, const MmsUiCanvasRectV1* rect, float x, float y, uint32_t* outHit) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!rect || !outHit || !std::isfinite(rect->x) || !std::isfinite(rect->y) || !std::isfinite(rect->width) ||
                    !std::isfinite(rect->height) || rect->width < 0.0f || rect->height < 0.0f ||
                    !std::isfinite(x) || !std::isfinite(y)) return MMS_E_ARGUMENT;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                int cx0, cy0, cx1, cy1;
                EffectiveCanvasClip(*it->second, cx0, cy0, cx1, cy1);
                const bool inRect = x >= rect->x && x < rect->x + rect->width && y >= rect->y && y < rect->y + rect->height;
                const bool inClip = x >= float(cx0) && x < float(cx1) && y >= float(cy0) && y < float(cy1);
                *outHit = (inRect && inClip) ? 1u : 0u;
                return MMS_OK;
            });
        };
        api.acquirePixels = [](void* p, MmsHandle handle, MmsUiCanvasPixelsV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!out || out->h.size < sizeof(MmsUiCanvasPixelsV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                auto it = host.uiCanvases.find(handle);
                if (it == host.uiCanvases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                auto& c = *it->second;
                const MmsHandle lease = host.nextCanvasLease++;
                host.canvasLeases.emplace(lease, CanvasLease{&i, handle});
                ++c.activeLeases;
                *out = {Header<MmsUiCanvasPixelsV1>(), lease, c.pixels.data(), c.width, c.height, c.width * 4u, 0u};
                return MMS_OK;
            });
        };
        api.releasePixels = [](void* p, MmsHandle lease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto lit = host.canvasLeases.find(lease);
                if (lit == host.canvasLeases.end() || lit->second.owner != &i) return MMS_E_NOT_FOUND;
                const MmsHandle canvasHandle = lit->second.canvas;
                host.canvasLeases.erase(lit);
                if (auto cit = host.uiCanvases.find(canvasHandle); cit != host.uiCanvases.end() && cit->second->activeLeases) {
                    --cit->second->activeLeases;
                }
                return MMS_OK;
            });
        };
        return api;
    }
    MmsAnimationTimeApiV1 AnimationTimeApi(Instance& client) {
        MmsAnimationTimeApiV1 api{}; api.h = Header<MmsAnimationTimeApiV1>(); api.context = &client;
        api.getTiming = [](void*, MmsAnimationTimingV1* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                if (!out || out->h.size < sizeof(MmsAnimationTimingV1)) return MMS_E_ARGUMENT;
                if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                *out = {Header<MmsAnimationTimingV1>(), 30u, 1u, 30u, 0u, frame_limits::minimum, frame_limits::maximum};
                return MMS_OK;
            });
        };
        api.frameToTime = [](void*, double frame, MmsTime* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                if (!out || !std::isfinite(frame) || frame < double(frame_limits::minimum) || frame > double(frame_limits::maximum))
                    return MMS_E_ARGUMENT;
                constexpr uint64_t kSubScale = 1000ull;
                constexpr uint64_t kBaseDen = 30ull * kSubScale;
                const int64_t scaled = int64_t(std::llround(frame * double(kSubScale)));
                const uint64_t absScaled = scaled < 0 ? uint64_t(-(scaled + 1)) + 1ull : uint64_t(scaled);
                const uint64_t g = std::gcd(absScaled, kBaseDen);
                *out = {scaled / int64_t(g), kBaseDen / g};
                return MMS_OK;
            });
        };
        api.timeToFrame = [](void*, MmsTime time, double* outFrame) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                if (!outFrame || !time.denominator) return MMS_E_ARGUMENT;
                const double frame = (double(time.numerator) * 30.0) / double(time.denominator);
                if (!std::isfinite(frame)) return MMS_E_ARGUMENT;
                *outFrame = frame;
                return MMS_OK;
            });
        };
        api.clampFrame = [](void*, int32_t frame, int32_t* outFrame) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                if (!outFrame) return MMS_E_ARGUMENT;
                *outFrame = (std::clamp)(frame, frame_limits::minimum, frame_limits::maximum);
                return MMS_OK;
            });
        };
        api.quantizeTime = [](void*, MmsTime time, uint32_t mode, MmsTime* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                if (!out || !time.denominator || mode > MMS_TIME_QUANTIZE_CEIL) return MMS_E_ARGUMENT;
                const double raw = (double(time.numerator) * 30.0) / double(time.denominator);
                if (!std::isfinite(raw)) return MMS_E_ARGUMENT;
                double q = mode == MMS_TIME_QUANTIZE_FLOOR ? std::floor(raw)
                         : mode == MMS_TIME_QUANTIZE_CEIL ? std::ceil(raw)
                         : std::round(raw);
                q = (std::clamp)(q, double(frame_limits::minimum), double(frame_limits::maximum));
                *out = {int64_t(q), 30ull};
                return MMS_OK;
            });
        };
        return api;
    }
    static uint64_t SplitMix64(uint64_t x) noexcept {
        x += 0x9e3779b97f4a7c15ull;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return x ^ (x >> 31);
    }
    static uint32_t Fnv1a32(const uint8_t* data, size_t len) noexcept {
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < len; ++i) { h ^= data[i]; h *= 16777619u; }
        return h;
    }
    MmsTopologyApiV1 TopologyApi(Instance& client) {
        MmsTopologyApiV1 api{}; api.h = Header<MmsTopologyApiV1>(); api.context = &client;
        api.deriveId = [](void*, MmsObjectRef object, uint32_t domain, MmsId sourceId, uint64_t salt, MmsId* outId) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                if (!outId || domain < MMS_TOPOLOGY_VERTEX || domain > MMS_TOPOLOGY_JOINT) return MMS_E_ARGUMENT;
                uint64_t a = SplitMix64(object.id.lo ^ (uint64_t(domain) << 48) ^ sourceId.lo);
                uint64_t b = SplitMix64(object.id.hi ^ sourceId.hi ^ salt ^ 0x517cc1b727220a95ull);
                a = SplitMix64(a ^ b ^ salt);
                b = SplitMix64(b ^ a ^ uint64_t(domain));
                if (!a && !b) a = 1ull;
                *outId = {a, b};
                return MMS_OK;
            });
        };
        api.registerMap = [](void* p, MmsObjectRef object, MmsSpan entries, MmsHandle* outMap) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!outMap || !entries.data || !entries.count || entries.count > kMaxTopologyEntriesPerMap ||
                    entries.stride != sizeof(MmsTopologyEntryV1) || entries.recordVersion != 1u) return MMS_E_ARGUMENT;
                uint32_t owned = 0;
                for (const auto& [h, m] : host.topologyMaps) if (m->owner == &i) ++owned;
                if (owned >= kMaxTopologyMapsPerPlugin) return MMS_E_BUSY;
                auto rec = std::make_shared<TopologyMapRecord>();
                rec->owner = &i; rec->object = object;
                rec->entries.reserve(size_t(entries.count));
                const auto* base = static_cast<const uint8_t*>(entries.data);
                for (uint64_t idx = 0; idx < entries.count; ++idx) {
                    MmsTopologyEntryV1 e{};
                    std::memcpy(&e, base + idx * entries.stride, sizeof(e));
                    if (e.h.size != sizeof(e) || e.reserved || e.domain < MMS_TOPOLOGY_VERTEX || e.domain > MMS_TOPOLOGY_JOINT ||
                        (!e.generatedId.lo && !e.generatedId.hi)) return MMS_E_ARGUMENT;
                    if (e.h.major != 1 || e.h.minor != 0) return MMS_E_VERSION;
                    if (!rec->byGenerated.emplace(e.generatedId, rec->entries.size()).second) return MMS_E_CONFLICT;
                    rec->domainMask |= (1u << e.domain);
                    rec->entries.push_back(e);
                }
                const MmsHandle handle = host.nextTopologyMap++;
                rec->handle = handle;
                host.topologyMaps.emplace(handle, std::move(rec));
                *outMap = handle;
                return MMS_OK;
            });
        };
        api.unregisterMap = [](void* p, MmsHandle map) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.topologyMaps.find(map);
                if (it == host.topologyMaps.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                if (it->second->activeLeases) return MMS_E_BUSY;
                host.topologyMaps.erase(it);
                return MMS_OK;
            });
        };
        api.queryMapInfo = [](void* p, MmsHandle map, MmsTopologyMapInfoV1* outInfo) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outInfo || outInfo->h.size < sizeof(MmsTopologyMapInfoV1)) return MMS_E_ARGUMENT;
                if (outInfo->h.major != 1 || outInfo->h.minor != 0) return MMS_E_VERSION;
                auto it = host.topologyMaps.find(map);
                if (it == host.topologyMaps.end()) return MMS_E_NOT_FOUND;
                const auto& m = *it->second;
                *outInfo = {Header<MmsTopologyMapInfoV1>(), m.handle, m.object, m.revision, uint32_t(m.entries.size()), m.domainMask};
                return MMS_OK;
            });
        };
        api.resolveSource = [](void* p, MmsHandle map, MmsId generatedId, MmsTopologyEntryV1* outEntry) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outEntry || outEntry->h.size < sizeof(MmsTopologyEntryV1)) return MMS_E_ARGUMENT;
                if (outEntry->h.major != 1 || outEntry->h.minor != 0) return MMS_E_VERSION;
                auto it = host.topologyMaps.find(map);
                if (it == host.topologyMaps.end()) return MMS_E_NOT_FOUND;
                const auto& m = *it->second;
                auto found = m.byGenerated.find(generatedId);
                if (found == m.byGenerated.end()) return MMS_E_NOT_FOUND;
                *outEntry = m.entries[found->second];
                return MMS_OK;
            });
        };
        api.resolveGenerated = [](void* p, MmsHandle map, MmsId sourceId, uint32_t domain, MmsSpan* outEntries, MmsHandle* outLease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outEntries || !outLease || (domain && (domain < MMS_TOPOLOGY_VERTEX || domain > MMS_TOPOLOGY_JOINT))) return MMS_E_ARGUMENT;
                auto it = host.topologyMaps.find(map);
                if (it == host.topologyMaps.end()) return MMS_E_NOT_FOUND;
                auto& m = *it->second;
                auto lease = std::make_shared<TopologyLease>();
                lease->owner = &i; lease->map = map;
                for (const auto& e : m.entries) {
                    if (e.sourceId.lo == sourceId.lo && e.sourceId.hi == sourceId.hi && (!domain || e.domain == domain)) {
                        lease->entries.push_back(e);
                    }
                }
                const MmsHandle lh = host.nextTopologyLease++;
                ++m.activeLeases;
                *outEntries = {lease->entries.empty() ? nullptr : lease->entries.data(), lease->entries.size(), sizeof(MmsTopologyEntryV1), 1u};
                *outLease = lh;
                host.topologyLeases.emplace(lh, std::move(lease));
                return MMS_OK;
            });
        };
        api.releaseLease = [](void* p, MmsHandle lease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto lit = host.topologyLeases.find(lease);
                if (lit == host.topologyLeases.end() || lit->second->owner != &i) return MMS_E_NOT_FOUND;
                const MmsHandle mh = lit->second->map;
                host.topologyLeases.erase(lit);
                if (auto mit = host.topologyMaps.find(mh); mit != host.topologyMaps.end() && mit->second->activeLeases) {
                    --mit->second->activeLeases;
                }
                return MMS_OK;
            });
        };
        return api;
    }
    MmsSchemaDataApiV1 SchemaDataApi(Instance& client) {
        MmsSchemaDataApiV1 api{}; api.h = Header<MmsSchemaDataApiV1>(); api.context = &client;
        api.registerSchema = [](void* p, const MmsSchemaDescV1* desc, MmsHandle* outSchema) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || !outSchema || desc->h.size != sizeof(*desc) || desc->flags || !desc->version ||
                    !desc->maxBytes || desc->maxBytes > kMaxSchemaBlockBytes) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                const auto sid = String(desc->schemaId);
                if (!ValidId(sid)) return MMS_E_ARGUMENT;
                if (host.dataSchemas.count(sid)) return MMS_E_CONFLICT;
                uint32_t owned = 0;
                for (const auto& [k, s] : host.dataSchemas) if (s.owner == &i) ++owned;
                if (owned >= kMaxSchemasPerPlugin) return MMS_E_BUSY;
                const MmsHandle sh = host.nextDataSchema++;
                host.dataSchemas.emplace(sid, SchemaRecord{&i, sh, sid, desc->version, desc->flags, desc->maxBytes});
                *outSchema = sh;
                return MMS_OK;
            });
        };
        api.unregisterSchema = [](void* p, MmsHandle schema) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                for (auto it = host.dataSchemas.begin(); it != host.dataSchemas.end(); ++it) {
                    if (it->second.handle == schema && it->second.owner == &i) {
                        host.dataSchemas.erase(it);
                        return MMS_OK;
                    }
                }
                return MMS_E_NOT_FOUND;
            });
        };
        api.putBlock = [](void* p, MmsObjectRef target, MmsString schemaId, uint32_t version, MmsBytes payload) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if ((payload.bytes && !payload.data) || !version) return MMS_E_ARGUMENT;
                const auto sid = String(schemaId);
                auto sit = host.dataSchemas.find(sid);
                if (sit == host.dataSchemas.end()) return MMS_E_NOT_FOUND;
                if (sit->second.owner != &i) return MMS_E_ARGUMENT;
                if (payload.bytes > sit->second.maxBytes) return MMS_E_MEMORY;
                const DataBlockKey key{target.id.lo, target.id.hi, target.generation, sid};
                uint64_t totalOwned = 0;
                for (const auto& [k, b] : host.dataBlocks) {
                    if (b.ownerPlugin == i.ui.id && !(k.lo == key.lo && k.hi == key.hi && k.gen == key.gen && k.schemaId == key.schemaId))
                        totalOwned += b.payload.size();
                }
                if (payload.bytes > kMaxSchemaBlockBytes || totalOwned > kMaxSchemaBlockBytes - payload.bytes) return MMS_E_MEMORY;
                auto& rec = host.dataBlocks[key];
                const uint64_t nextRev = rec.schemaId.empty() ? 1ull : rec.revision + 1ull;
                rec.schemaId = sid; rec.ownerPlugin = i.ui.id; rec.target = target;
                rec.version = version; rec.flags = 0u; rec.revision = nextRev;
                rec.payload.resize(size_t(payload.bytes));
                if (payload.bytes) std::memcpy(rec.payload.data(), payload.data, size_t(payload.bytes));
                return MMS_OK;
            });
        };
        api.getBlock = [](void* p, MmsObjectRef target, MmsString schemaId, MmsDataBlockMetaV1* outMeta, MmsBytes* outPayload, MmsHandle* outLease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outMeta || !outPayload || !outLease || outMeta->h.size < sizeof(MmsDataBlockMetaV1)) return MMS_E_ARGUMENT;
                if (outMeta->h.major != 1 || outMeta->h.minor != 0) return MMS_E_VERSION;
                const DataBlockKey key{target.id.lo, target.id.hi, target.generation, String(schemaId)};
                auto it = host.dataBlocks.find(key);
                if (it == host.dataBlocks.end()) return MMS_E_NOT_FOUND;
                const auto& b = it->second;
                auto lease = std::make_shared<DataBlockLease>();
                lease->owner = &i; lease->schemaId = b.schemaId; lease->ownerPlugin = b.ownerPlugin; lease->bytes = b.payload;
                const MmsHandle lh = host.nextDataLease++;
                *outMeta = {Header<MmsDataBlockMetaV1>(), Text(lease->schemaId), Text(lease->ownerPlugin), b.target,
                    b.version, b.flags, lease->bytes.size(), b.revision};
                *outPayload = {lease->bytes.empty() ? nullptr : lease->bytes.data(), lease->bytes.size()};
                *outLease = lh;
                host.dataBlockLeases.emplace(lh, std::move(lease));
                return MMS_OK;
            });
        };
        api.removeBlock = [](void* p, MmsObjectRef target, MmsString schemaId) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                const DataBlockKey key{target.id.lo, target.id.hi, target.generation, String(schemaId)};
                auto it = host.dataBlocks.find(key);
                if (it == host.dataBlocks.end()) return MMS_E_NOT_FOUND;
                if (!(it->second.flags & MMS_DATA_BLOCK_UNKNOWN) && it->second.ownerPlugin != i.ui.id) return MMS_E_ARGUMENT;
                host.dataBlocks.erase(it);
                return MMS_OK;
            });
        };
        api.exportBlocks = [](void* p, MmsObjectRef target, MmsBytes* outBlob, MmsHandle* outLease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outBlob || !outLease) return MMS_E_ARGUMENT;
                std::vector<const DataBlockRecord*> matched;
                for (const auto& [k, b] : host.dataBlocks) {
                    if (k.lo == target.id.lo && k.hi == target.id.hi && k.gen == target.generation) matched.push_back(&b);
                }
                std::vector<uint8_t> body;
                const auto appendU32 = [&](uint32_t v) { const uint8_t* ptr = reinterpret_cast<const uint8_t*>(&v); body.insert(body.end(), ptr, ptr + 4); };
                const auto appendU64 = [&](uint64_t v) { const uint8_t* ptr = reinterpret_cast<const uint8_t*>(&v); body.insert(body.end(), ptr, ptr + 8); };
                for (const auto* b : matched) {
                    appendU32(uint32_t(b->schemaId.size()));
                    appendU32(uint32_t(b->ownerPlugin.size()));
                    appendU32(b->version);
                    appendU32(b->flags);
                    appendU64(uint64_t(b->payload.size()));
                    body.insert(body.end(), b->schemaId.begin(), b->schemaId.end());
                    body.insert(body.end(), b->ownerPlugin.begin(), b->ownerPlugin.end());
                    body.insert(body.end(), b->payload.begin(), b->payload.end());
                }
                auto lease = std::make_shared<DataBlockLease>();
                lease->owner = &i;
                lease->bytes.resize(16u + body.size());
                std::memcpy(lease->bytes.data(), "MMSD", 4u);
                const uint32_t ver = 1u, cnt = uint32_t(matched.size()), crc = Fnv1a32(body.data(), body.size());
                std::memcpy(lease->bytes.data() + 4u, &ver, 4u);
                std::memcpy(lease->bytes.data() + 8u, &cnt, 4u);
                std::memcpy(lease->bytes.data() + 12u, &crc, 4u);
                if (!body.empty()) std::memcpy(lease->bytes.data() + 16u, body.data(), body.size());
                const MmsHandle lh = host.nextDataLease++;
                *outBlob = {lease->bytes.data(), lease->bytes.size()};
                *outLease = lh;
                host.dataBlockLeases.emplace(lh, std::move(lease));
                return MMS_OK;
            });
        };
        api.importBlocks = [](void* p, MmsObjectRef target, MmsBytes blob) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!blob.data || blob.bytes < 16u || blob.bytes > kMaxSchemaBlockBytes) return MMS_E_ARGUMENT;
                const auto* raw = static_cast<const uint8_t*>(blob.data);
                if (std::memcmp(raw, "MMSD", 4u) != 0) return MMS_E_ARGUMENT;
                uint32_t ver = 0, cnt = 0, crc = 0;
                std::memcpy(&ver, raw + 4u, 4u);
                std::memcpy(&cnt, raw + 8u, 4u);
                std::memcpy(&crc, raw + 12u, 4u);
                if (ver != 1u) return MMS_E_VERSION;
                if (cnt > 4096u || Fnv1a32(raw + 16u, size_t(blob.bytes - 16u)) != crc) return MMS_E_ARGUMENT;
                size_t off = 16u;
                std::vector<DataBlockRecord> parsed;
                parsed.reserve(cnt);
                for (uint32_t idx = 0; idx < cnt; ++idx) {
                    if (blob.bytes - off < 24u) return MMS_E_ARGUMENT;
                    uint32_t sLen = 0, oLen = 0, bVer = 0, bFlags = 0; uint64_t pLen = 0;
                    std::memcpy(&sLen, raw + off, 4u); off += 4u;
                    std::memcpy(&oLen, raw + off, 4u); off += 4u;
                    std::memcpy(&bVer, raw + off, 4u); off += 4u;
                    std::memcpy(&bFlags, raw + off, 4u); off += 4u;
                    std::memcpy(&pLen, raw + off, 8u); off += 8u;
                    if (!sLen || sLen > 256u || oLen > 256u || pLen > kMaxSchemaBlockBytes ||
                        uint64_t(sLen) + uint64_t(oLen) + pLen > blob.bytes - off) return MMS_E_ARGUMENT;
                    DataBlockRecord rec{};
                    rec.schemaId.assign(reinterpret_cast<const char*>(raw + off), sLen); off += sLen;
                    rec.ownerPlugin.assign(reinterpret_cast<const char*>(raw + off), oLen); off += oLen;
                    rec.target = target; rec.version = bVer;
                    rec.flags = host.dataSchemas.count(rec.schemaId) ? (bFlags & ~MMS_DATA_BLOCK_UNKNOWN) : (bFlags | MMS_DATA_BLOCK_UNKNOWN);
                    rec.payload.assign(raw + off, raw + off + size_t(pLen)); off += size_t(pLen);
                    parsed.push_back(std::move(rec));
                }
                if (off != blob.bytes) return MMS_E_ARGUMENT;
                for (auto& rec : parsed) {
                    const DataBlockKey key{target.id.lo, target.id.hi, target.generation, rec.schemaId};
                    auto& dst = host.dataBlocks[key];
                    rec.revision = dst.schemaId.empty() ? 1ull : dst.revision + 1ull;
                    dst = std::move(rec);
                }
                return MMS_OK;
            });
        };
        api.releaseLease = [](void* p, MmsHandle lease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.dataBlockLeases.find(lease);
                if (it == host.dataBlockLeases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                host.dataBlockLeases.erase(it);
                return MMS_OK;
            });
        };
        return api;
    }
    MmsFormatRegistryApiV1 FormatRegistryApi(Instance& client) {
        MmsFormatRegistryApiV1 api{}; api.h = Header<MmsFormatRegistryApiV1>(); api.context = &client;
        api.registerProvider = [](void* p, const MmsFormatProviderDescV1* desc, MmsHandle* outHandle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || !outHandle || desc->h.size != sizeof(*desc) || !desc->capabilities ||
                    (desc->capabilities & ~kFormatCapsMask) || !desc->probe) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                const bool hasAnyLifecycle = desc->prepare || desc->commit || desc->cancel;
                if (hasAnyLifecycle && (!desc->prepare || !desc->commit || !desc->cancel)) return MMS_E_ARGUMENT;
                const auto fid = String(desc->formatId), name = String(desc->displayName), ext = String(desc->extensions);
                if (!ValidId(fid) || name.empty() || ext.empty() || name.size() > 256u || ext.size() > 256u) return MMS_E_ARGUMENT;
                if (host.formatProviders.count(fid)) return MMS_E_CONFLICT;
                uint32_t owned = 0;
                for (const auto& [k, rec] : host.formatProviders) if (rec.owner == &i) ++owned;
                if (owned >= kMaxFormatProvidersPerPlugin) return MMS_E_BUSY;
                const MmsHandle h = host.nextFormatProvider++;
                host.formatProviders.emplace(fid, FormatProviderRecord{
                    &i, h, fid, i.ui.id, name, ext, desc->capabilities, desc->priority,
                    desc->context, desc->probe, desc->prepare, desc->commit, desc->cancel});
                *outHandle = h;
                return MMS_OK;
            });
        };
        api.unregisterProvider = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                for (auto it = host.formatProviders.begin(); it != host.formatProviders.end(); ++it) {
                    if (it->second.handle == handle && it->second.owner == &i) {
                        host.formatProviders.erase(it);
                        return MMS_OK;
                    }
                }
                return MMS_E_NOT_FOUND;
            });
        };
        api.enumerate = [](void* p, MmsSpan* outInfos, MmsHandle* outLease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outInfos || !outLease) return MMS_E_ARGUMENT;
                std::vector<const FormatProviderRecord*> ordered;
                ordered.reserve(host.formatProviders.size());
                for (const auto& [k, rec] : host.formatProviders) ordered.push_back(&rec);
                std::sort(ordered.begin(), ordered.end(), [](const FormatProviderRecord* a, const FormatProviderRecord* b) {
                    return a->priority != b->priority ? a->priority > b->priority : a->formatId < b->formatId;
                });
                auto lease = std::make_shared<FormatEnumLease>();
                lease->owner = &i;
                lease->infos.reserve(ordered.size());
                const auto store = [&](const std::string& s) -> MmsString {
                    lease->strings.push_back(s);
                    return Text(lease->strings.back());
                };
                for (const auto* rec : ordered) {
                    lease->infos.push_back({Header<MmsFormatInfoV1>(), store(rec->formatId), store(rec->ownerPlugin),
                        store(rec->displayName), store(rec->extensions), rec->capabilities, rec->priority});
                }
                const MmsHandle lh = host.nextFormatLease++;
                *outInfos = {lease->infos.empty() ? nullptr : lease->infos.data(), lease->infos.size(), sizeof(MmsFormatInfoV1), 1u};
                *outLease = lh;
                host.formatLeases.emplace(lh, std::move(lease));
                return MMS_OK;
            });
        };
        api.probePath = [](void* p, MmsString formatId, MmsString path, MmsFormatProbeResultV1* outResult) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outResult || outResult->h.size < sizeof(MmsFormatProbeResultV1) || !path.data || !path.bytes) return MMS_E_ARGUMENT;
                if (outResult->h.major != 1 || outResult->h.minor != 0) return MMS_E_VERSION;
                auto it = host.formatProviders.find(String(formatId));
                if (it == host.formatProviders.end()) return MMS_E_NOT_FOUND;
                const auto rec = it->second;
                if (!rec.owner || rec.owner->stopping.load()) return MMS_E_NOT_READY;
                MmsFormatProbeResultV1 candidate{}; candidate.h = Header<MmsFormatProbeResultV1>();
                ++host.active;
                const auto r = Boundary([&] { return rec.probe(rec.context, path, &candidate); });
                --host.active;
                if (r != MMS_OK) return r;
                if (candidate.confidence > 100u || candidate.reserved) return MMS_E_FAILED;
                *outResult = candidate;
                return MMS_OK;
            });
        };
        api.releaseLease = [](void* p, MmsHandle lease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.formatLeases.find(lease);
                if (it == host.formatLeases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                host.formatLeases.erase(it);
                return MMS_OK;
            });
        };
        api.queryCandidateData = [](void* p, MmsHandle /*candidate*/, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
                if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
                if (outStruct) {
                    if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
                    MmsHeader header{};
                    std::memcpy(&header, outStruct, sizeof(header));
                    if (header.size != outSize) return MMS_E_ARGUMENT;
                    if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
                }
                return MMS_E_UNSUPPORTED;
            });
        };
        return api;
    }
    MmsComputeDeformerApiV1 ComputeDeformerApi(Instance& client) {
        MmsComputeDeformerApiV1 api{}; api.h = Header<MmsComputeDeformerApiV1>(); api.context = &client;
        api.getCapabilities = [](void* p, MmsComputeCapsV1* outCaps) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outCaps || outCaps->h.size < sizeof(MmsComputeCapsV1)) return MMS_E_ARGUMENT;
                if (outCaps->h.major != 1 || outCaps->h.minor != 0) return MMS_E_VERSION;
                const uint32_t threads = (std::max)(1u, std::thread::hardware_concurrency());
                *outCaps = {Header<MmsComputeCapsV1>(), MMS_COMPUTE_CPU,
                    threads, kMaxDeformersPerPlugin, MMS_DEFORMER_CAP_GPU_DX12};
                return MMS_OK;
            });
        };
        api.registerDeformer = [](void* p, const MmsDeformerDescV1* desc, MmsHandle* outHandle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                const uint32_t allowedFlags = MMS_DEFORMER_FLAG_THREAD_SAFE_CHUNK | MMS_DEFORMER_FLAG_IN_PLACE_SAFE | MMS_DEFORMER_FLAG_GPU_DX12;
                const bool hasCpu = desc && desc->evaluate != nullptr;
                const bool hasGpu = desc && (desc->flags & MMS_DEFORMER_FLAG_GPU_DX12) != 0 && desc->evaluateGpuDx12 != nullptr;
                if (!desc || !outHandle || desc->h.size != sizeof(*desc) ||
                    (desc->flags & ~allowedFlags) ||
                    desc->reserved ||
                    desc->stage < MMS_DEFORMER_STAGE_PRE_SKIN || desc->stage > MMS_DEFORMER_STAGE_POST_PHYSICS ||
                    (!hasCpu && !hasGpu) ||
                    ((desc->flags & MMS_DEFORMER_FLAG_GPU_DX12) && !desc->evaluateGpuDx12)) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                const auto did = String(desc->deformerId);
                if (!ValidId(did)) return MMS_E_ARGUMENT;
                if (host.computeDeformers.count(did)) return MMS_E_CONFLICT;
                uint32_t owned = 0;
                for (const auto& [k, rec] : host.computeDeformers) if (rec.owner == &i) ++owned;
                if (owned >= kMaxDeformersPerPlugin) return MMS_E_BUSY;
                const MmsHandle h = host.nextComputeDeformer++;
                host.computeDeformers.emplace(did, DeformerRecord{&i, h, did, desc->stage, desc->order, desc->flags, desc->context, desc->evaluate, desc->evaluateGpuDx12});
                *outHandle = h;
                return MMS_OK;
            });
        };
        api.unregisterDeformer = [](void* p, MmsHandle handle) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                for (auto it = host.computeDeformers.begin(); it != host.computeDeformers.end(); ++it) {
                    if (it->second.handle == handle && it->second.owner == &i) {
                        host.computeDeformers.erase(it);
                        return MMS_OK;
                    }
                }
                return MMS_E_NOT_FOUND;
            });
        };
        api.evaluateStage = [](void* p, uint32_t stage, const MmsDeformerEvalInputV1* input, MmsDeformerEvalOutputV1* output) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (stage < MMS_DEFORMER_STAGE_PRE_SKIN || stage > MMS_DEFORMER_STAGE_POST_PHYSICS ||
                    !input || !output || input->h.size != sizeof(*input) || output->h.size != sizeof(*output) ||
                    !input->vertexCount || input->vertexCount > kMaxDeformerVertices || output->vertexCount != input->vertexCount ||
                    !input->positions || !output->outPositions || (output->outNormals && !input->normals)) return MMS_E_ARGUMENT;
                if (input->h.major != 1 || input->h.minor != 0 || output->h.major != 1 || output->h.minor != 0) return MMS_E_VERSION;
                std::vector<DeformerRecord> chain;
                for (const auto& [k, rec] : host.computeDeformers) {
                    if (rec.stage == stage && rec.evaluate && rec.owner && !rec.owner->stopping.load()) chain.push_back(rec);
                }
                std::sort(chain.begin(), chain.end(), [](const DeformerRecord& a, const DeformerRecord& b) {
                    return a.order != b.order ? a.order < b.order : a.handle < b.handle;
                });
                const size_t floats = size_t(input->vertexCount) * 3u;
                if (chain.empty()) {
                    if (output->outPositions != input->positions)
                        std::memcpy(output->outPositions, input->positions, floats * sizeof(float));
                    if (output->outNormals && output->outNormals != input->normals)
                        std::memcpy(output->outNormals, input->normals, floats * sizeof(float));
                    output->changedCount = 0u;
                    return MMS_OK;
                }
                static thread_local std::vector<float> curPos, nextPos, curNorm, nextNorm;
                curPos.assign(input->positions, input->positions + floats);
                nextPos.assign(curPos.begin(), curPos.end());
                if (output->outNormals) {
                    curNorm.assign(input->normals, input->normals + floats);
                    nextNorm.assign(curNorm.begin(), curNorm.end());
                }
                uint32_t totalChanged = 0u;
                const size_t chainCount = chain.size();
                static auto deformerQueryData = [](void*, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
                    if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
                    if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
                    if (outStruct) {
                        if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
                        MmsHeader header{};
                        std::memcpy(&header, outStruct, sizeof(header));
                        if (header.size != outSize) return MMS_E_ARGUMENT;
                        if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
                    }
                    return MMS_E_UNSUPPORTED;
                };
                for (size_t idx = 0; idx < chainCount; ++idx) {
                    const auto& rec = chain[idx];
                    const bool inPlace = (rec.flags & MMS_DEFORMER_FLAG_IN_PLACE_SAFE) != 0;
                    const bool chunkSafe = (rec.flags & MMS_DEFORMER_FLAG_THREAD_SAFE_CHUNK) != 0 && input->vertexCount >= 32768u;
                    float* dstPos = inPlace ? curPos.data() : nextPos.data();
                    float* dstNorm = output->outNormals ? (inPlace ? curNorm.data() : nextNorm.data()) : nullptr;
                    MmsResult r = MMS_OK;
                    uint32_t stepChanged = 0u;
                    ++host.active;
                    if (chunkSafe) {
                        const uint32_t total = input->vertexCount;
                        const uint32_t chunkSize = 8192u;
                        const int numChunks = static_cast<int>((total + chunkSize - 1u) / chunkSize);
                        std::atomic<MmsResult> firstErr{MMS_OK};
                        std::atomic<uint32_t> changedAcc{0u};
#pragma omp parallel for schedule(static)
                        for (int c = 0; c < numChunks; ++c) {
                            if (firstErr.load(std::memory_order_relaxed) != MMS_OK) continue;
                            const uint32_t offset = static_cast<uint32_t>(c) * chunkSize;
                            const uint32_t count = (std::min)(chunkSize, total - offset);
                            MmsDeformerEvalInputV1 stepIn = *input;
                            stepIn.vertexCount = count;
                            stepIn.positions = curPos.data() + static_cast<size_t>(offset) * 3u;
                            stepIn.normals = output->outNormals
                                ? (curNorm.data() + static_cast<size_t>(offset) * 3u)
                                : (input->normals ? input->normals + static_cast<size_t>(offset) * 3u : nullptr);
                            stepIn.weights = input->weights ? input->weights + offset : nullptr;
                            stepIn.vertexOffset = offset;
                            stepIn.totalVertexCount = total;
                            stepIn.dataContext = nullptr;
                            stepIn.queryData = deformerQueryData;
                            MmsDeformerEvalOutputV1 stepOut{Header<MmsDeformerEvalOutputV1>(), count, 0u,
                                dstPos + static_cast<size_t>(offset) * 3u,
                                dstNorm ? (dstNorm + static_cast<size_t>(offset) * 3u) : nullptr};
                            const auto cr = Boundary([&] { return rec.evaluate(rec.context, &stepIn, &stepOut); });
                            if (cr != MMS_OK) {
                                MmsResult expected = MMS_OK;
                                firstErr.compare_exchange_strong(expected, cr, std::memory_order_relaxed);
                            } else {
                                changedAcc.fetch_add(stepOut.changedCount, std::memory_order_relaxed);
                            }
                        }
                        r = firstErr.load(std::memory_order_relaxed);
                        stepChanged = changedAcc.load(std::memory_order_relaxed);
                    } else {
                        MmsDeformerEvalInputV1 stepIn = *input;
                        stepIn.positions = curPos.data();
                        stepIn.normals = output->outNormals ? curNorm.data() : input->normals;
                        stepIn.vertexOffset = 0u;
                        stepIn.totalVertexCount = input->vertexCount;
                        stepIn.dataContext = nullptr;
                        stepIn.queryData = deformerQueryData;
                        MmsDeformerEvalOutputV1 stepOut{Header<MmsDeformerEvalOutputV1>(), input->vertexCount, 0u,
                            dstPos, dstNorm};
                        r = Boundary([&] { return rec.evaluate(rec.context, &stepIn, &stepOut); });
                        stepChanged = stepOut.changedCount;
                    }
                    --host.active;
                    if (r != MMS_OK) return r;
                    for (size_t k = 0; k < floats; ++k) if (!std::isfinite(dstPos[k])) return MMS_E_ARGUMENT;
                    if (dstNorm) for (size_t k = 0; k < floats; ++k) if (!std::isfinite(dstNorm[k])) return MMS_E_ARGUMENT;
                    if (!inPlace) {
                        curPos.swap(nextPos);
                        if (output->outNormals) curNorm.swap(nextNorm);
                        if (idx + 1u < chainCount && (chain[idx + 1u].flags & MMS_DEFORMER_FLAG_IN_PLACE_SAFE) == 0) {
                            std::memcpy(nextPos.data(), curPos.data(), floats * sizeof(float));
                            if (output->outNormals) std::memcpy(nextNorm.data(), curNorm.data(), floats * sizeof(float));
                        }
                    }
                    totalChanged = (std::max)(totalChanged, stepChanged);
                }
                std::memcpy(output->outPositions, curPos.data(), floats * sizeof(float));
                if (output->outNormals) std::memcpy(output->outNormals, curNorm.data(), floats * sizeof(float));
                output->changedCount = totalChanged;
                return MMS_OK;
            });
        };
        api.evaluateStageGpuDx12 = [](void* p, uint32_t stage, const MmsDx12DeformerFrameV1* frame) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (stage < MMS_DEFORMER_STAGE_PRE_SKIN || stage > MMS_DEFORMER_STAGE_POST_PHYSICS ||
                    !frame || frame->h.size != sizeof(*frame) ||
                    !frame->device || !frame->commands || !frame->vertexBuffer ||
                    !frame->vertexCount || frame->vertexStride < 12u ||
                    (frame->rangeCount && !frame->ranges)) return MMS_E_ARGUMENT;
                if (frame->h.major != 1 || frame->h.minor != 0) return MMS_E_VERSION;
                std::vector<DeformerRecord> chain;
                for (const auto& [k, rec] : host.computeDeformers) {
                    if (rec.stage == stage && (rec.flags & MMS_DEFORMER_FLAG_GPU_DX12) &&
                        rec.evaluateGpuDx12 && rec.owner && !rec.owner->stopping.load()) {
                        chain.push_back(rec);
                    }
                }
                if (chain.empty()) return MMS_OK;
                std::sort(chain.begin(), chain.end(), [](const DeformerRecord& a, const DeformerRecord& b) {
                    return a.order != b.order ? a.order < b.order : a.handle < b.handle;
                });
                ++host.active;
                MmsResult status = MMS_OK;
                for (size_t idx = 0; idx < chain.size(); ++idx) {
                    const auto& rec = chain[idx];
                    status = Boundary([&] { return rec.evaluateGpuDx12(rec.context, frame); });
                    if (status != MMS_OK) break;
                    if (idx + 1u < chain.size()) {
                        D3D12_RESOURCE_BARRIER uav{};
                        uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                        uav.UAV.pResource = frame->vertexBuffer;
                        frame->commands->ResourceBarrier(1, &uav);
                    }
                }
                --host.active;
                return status;
            });
        };
        return api;
    }
    MmsAnimationLayerApiV1 AnimationLayerApi(Instance& client) {
        MmsAnimationLayerApiV1 api{}; api.h = Header<MmsAnimationLayerApiV1>(); api.context = &client;
        api.createLayer = [](void* p, const MmsAnimationLayerDescV1* desc, MmsHandle* outLayer) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || !outLayer || desc->h.size != sizeof(*desc) ||
                    desc->blendMode > MMS_LAYER_BLEND_ADDITIVE ||
                    !std::isfinite(desc->weight) || desc->weight < 0.0f || desc->weight > 1.0f ||
                    desc->muted > 1u || desc->flags || desc->reserved) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                const auto lid = String(desc->layerId);
                if (!ValidId(lid)) return MMS_E_ARGUMENT;
                uint32_t owned = 0;
                for (const auto& [h, rec] : host.animLayers) {
                    if (rec.layerId == lid) return MMS_E_CONFLICT;
                    if (rec.owner == &i) ++owned;
                }
                if (owned >= kMaxAnimLayersPerPlugin) return MMS_E_BUSY;
                const MmsHandle h = host.nextAnimLayer++;
                host.animLayers.emplace(h, AnimLayerRecord{
                    &i, h, lid, i.ui.id, desc->target, desc->blendMode, desc->order, desc->weight, desc->muted, 1u, {}});
                *outLayer = h;
                return MMS_OK;
            });
        };
        api.updateLayer = [](void* p, MmsHandle layer, const MmsAnimationLayerDescV1* desc) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || desc->h.size != sizeof(*desc) ||
                    desc->blendMode > MMS_LAYER_BLEND_ADDITIVE ||
                    !std::isfinite(desc->weight) || desc->weight < 0.0f || desc->weight > 1.0f ||
                    desc->muted > 1u || desc->flags || desc->reserved) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                auto it = host.animLayers.find(layer);
                if (it == host.animLayers.end() || it->second.owner != &i) return MMS_E_NOT_FOUND;
                it->second.blendMode = desc->blendMode;
                it->second.order = desc->order;
                it->second.weight = desc->weight;
                it->second.muted = desc->muted;
                ++it->second.revision;
                return MMS_OK;
            });
        };
        api.removeLayer = [](void* p, MmsHandle layer) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.animLayers.find(layer);
                if (it == host.animLayers.end() || it->second.owner != &i) return MMS_E_NOT_FOUND;
                host.animLayers.erase(it);
                return MMS_OK;
            });
        };
        api.enumerateLayers = [](void* p, MmsObjectRef target, MmsSpan* outInfos, MmsHandle* outLease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outInfos || !outLease) return MMS_E_ARGUMENT;
                const bool filter = target.id.lo != 0u || target.id.hi != 0u || target.generation != 0u;
                std::vector<const AnimLayerRecord*> ordered;
                ordered.reserve(host.animLayers.size());
                for (const auto& [h, rec] : host.animLayers) {
                    if (!filter || (rec.target.id.lo == target.id.lo && rec.target.id.hi == target.id.hi &&
                                    rec.target.generation == target.generation)) {
                        ordered.push_back(&rec);
                    }
                }
                std::sort(ordered.begin(), ordered.end(), [](const AnimLayerRecord* a, const AnimLayerRecord* b) {
                    return a->order != b->order ? a->order < b->order : a->handle < b->handle;
                });
                auto lease = std::make_shared<AnimLayerEnumLease>();
                lease->owner = &i;
                lease->infos.reserve(ordered.size());
                const auto store = [&](const std::string& s) -> MmsString {
                    lease->strings.push_back(s);
                    return Text(lease->strings.back());
                };
                for (const auto* rec : ordered) {
                    lease->infos.push_back({
                        Header<MmsAnimationLayerInfoV1>(), rec->handle, store(rec->layerId), store(rec->ownerPlugin),
                        rec->target, rec->blendMode, rec->order, rec->weight, rec->muted,
                        static_cast<uint32_t>(rec->clips.size()), 0u, rec->revision});
                }
                const MmsHandle lh = host.nextAnimLayerLease++;
                *outInfos = {lease->infos.empty() ? nullptr : lease->infos.data(), lease->infos.size(),
                    sizeof(MmsAnimationLayerInfoV1), 1u};
                *outLease = lh;
                host.animLayerLeases.emplace(lh, std::move(lease));
                return MMS_OK;
            });
        };
        api.addClip = [](void* p, const MmsAnimationClipDescV1* desc, MmsHandle* outClip) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || !outClip || desc->h.size != sizeof(*desc) || desc->reserved ||
                    desc->startFrame > desc->endFrame ||
                    desc->startFrame < frame_limits::minimum || desc->endFrame > frame_limits::maximum ||
                    desc->sourceStartFrame < frame_limits::minimum || desc->sourceStartFrame > frame_limits::maximum ||
                    !std::isfinite(desc->speed) || desc->speed <= 0.0f ||
                    !std::isfinite(desc->weight) || desc->weight < 0.0f || desc->weight > 1.0f) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                const auto cid = String(desc->clipId);
                if (!ValidId(cid)) return MMS_E_ARGUMENT;
                auto it = host.animLayers.find(desc->layerHandle);
                if (it == host.animLayers.end() || it->second.owner != &i) return MMS_E_NOT_FOUND;
                for (const auto& existing : it->second.clips) {
                    if (existing.clipId == cid) return MMS_E_CONFLICT;
                }
                if (it->second.clips.size() >= kMaxClipsPerLayer) return MMS_E_BUSY;
                const MmsHandle ch = host.nextAnimClip++;
                it->second.clips.push_back({ch, cid, desc->startFrame, desc->endFrame, desc->sourceStartFrame, desc->speed, desc->weight});
                ++it->second.revision;
                *outClip = ch;
                return MMS_OK;
            });
        };
        api.removeClip = [](void* p, MmsHandle clip) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                for (auto& [h, rec] : host.animLayers) {
                    if (rec.owner != &i) continue;
                    for (auto cit = rec.clips.begin(); cit != rec.clips.end(); ++cit) {
                        if (cit->handle == clip) {
                            rec.clips.erase(cit);
                            ++rec.revision;
                            return MMS_OK;
                        }
                    }
                }
                return MMS_E_NOT_FOUND;
            });
        };
        api.evaluateLayerWeight = [](void* p, MmsHandle layer, double frame, float* outWeight) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outWeight || !std::isfinite(frame) ||
                    frame < double(frame_limits::minimum) || frame > double(frame_limits::maximum)) return MMS_E_ARGUMENT;
                auto it = host.animLayers.find(layer);
                if (it == host.animLayers.end()) return MMS_E_NOT_FOUND;
                const auto& rec = it->second;
                if (rec.muted) { *outWeight = 0.0f; return MMS_OK; }
                if (rec.clips.empty()) { *outWeight = rec.weight; return MMS_OK; }
                bool active = false;
                float bestClipWeight = 0.0f;
                for (const auto& clip : rec.clips) {
                    if (double(clip.startFrame) <= frame && frame <= double(clip.endFrame)) {
                        active = true;
                        bestClipWeight = (std::max)(bestClipWeight, clip.weight);
                    }
                }
                *outWeight = active ? (std::clamp)(rec.weight * bestClipWeight, 0.0f, 1.0f) : 0.0f;
                return MMS_OK;
            });
        };
        api.releaseLease = [](void* p, MmsHandle lease) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.animLayerLeases.find(lease);
                if (it == host.animLayerLeases.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                host.animLayerLeases.erase(it);
                return MMS_OK;
            });
        };
        return api;
    }
    MmsParameterTrackApiV1 ParameterTrackApi(Instance& client) {
        MmsParameterTrackApiV1 api{}; api.h = Header<MmsParameterTrackApiV1>(); api.context = &client;
        api.createTrack = [](void* p, const MmsParamTrackDescV1* desc, MmsHandle* outTrack) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!desc || !outTrack || desc->h.size != sizeof(*desc) || desc->flags ||
                    desc->components < 1u || desc->components > 4u) return MMS_E_ARGUMENT;
                if (desc->h.major != 1 || desc->h.minor != 0) return MMS_E_VERSION;
                for (uint32_t c = 0; c < desc->components; ++c) {
                    if (!std::isfinite(desc->defaultValues[c])) return MMS_E_ARGUMENT;
                }
                const auto tid = String(desc->trackId);
                if (!ValidId(tid)) return MMS_E_ARGUMENT;
                if (desc->layerHandle != 0 && !host.animLayers.count(desc->layerHandle)) return MMS_E_NOT_FOUND;
                uint32_t owned = 0;
                for (const auto& [h, rec] : host.paramTracks) {
                    if (rec.trackId == tid) return MMS_E_CONFLICT;
                    if (rec.owner == &i) ++owned;
                }
                if (owned >= kMaxParamTracksPerPlugin) return MMS_E_BUSY;
                ParamTrackRecord rec{};
                rec.owner = &i;
                rec.handle = host.nextParamTrack++;
                rec.trackId = tid;
                rec.target = desc->target;
                rec.layerHandle = desc->layerHandle;
                rec.components = desc->components;
                for (uint32_t c = 0; c < desc->components; ++c) rec.defaultValues[c] = desc->defaultValues[c];
                rec.revision = 1u;
                const MmsHandle th = rec.handle;
                host.paramTracks.emplace(th, std::move(rec));
                *outTrack = th;
                return MMS_OK;
            });
        };
        api.removeTrack = [](void* p, MmsHandle track) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                auto it = host.paramTracks.find(track);
                if (it == host.paramTracks.end() || it->second.owner != &i) return MMS_E_NOT_FOUND;
                host.paramTracks.erase(it);
                return MMS_OK;
            });
        };
        api.setKeys = [](void* p, MmsHandle track, MmsSpan keys) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                auto it = host.paramTracks.find(track);
                if (it == host.paramTracks.end() || it->second.owner != &i) return MMS_E_NOT_FOUND;
                if (keys.count > kMaxParamKeysPerTrack) return MMS_E_BUSY;
                if (keys.count > 0u && (!keys.data || keys.stride != sizeof(MmsParamKeyV1))) return MMS_E_ARGUMENT;
                if (keys.count > 0u && keys.recordVersion != 1u) return MMS_E_VERSION;
                auto& rec = it->second;
                std::vector<MmsParamKeyV1> staged;
                staged.reserve(keys.count);
                const auto* src = static_cast<const MmsParamKeyV1*>(keys.data);
                for (size_t idx = 0; idx < keys.count; ++idx) {
                    const auto& k = src[idx];
                    if (k.h.size != sizeof(MmsParamKeyV1) ||
                        k.interpolation > MMS_PARAM_INTERP_LINEAR ||
                        k.components != rec.components || k.reserved != 0u ||
                        k.frame < frame_limits::minimum || k.frame > frame_limits::maximum) return MMS_E_ARGUMENT;
                    if (k.h.major != 1 || k.h.minor != 0) return MMS_E_VERSION;
                    if (!staged.empty() && k.frame <= staged.back().frame) return MMS_E_ARGUMENT;
                    MmsParamKeyV1 copy = k;
                    for (uint32_t c = 0; c < rec.components; ++c) {
                        if (!std::isfinite(copy.values[c])) return MMS_E_ARGUMENT;
                    }
                    for (uint32_t c = rec.components; c < 4u; ++c) copy.values[c] = 0.0;
                    staged.push_back(copy);
                }
                rec.keys.swap(staged);
                ++rec.revision;
                return MMS_OK;
            });
        };
        api.sample = [](void* p, MmsHandle track, double frame, double outValues[4]) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outValues || !std::isfinite(frame) ||
                    frame < double(frame_limits::minimum) || frame > double(frame_limits::maximum)) return MMS_E_ARGUMENT;
                auto it = host.paramTracks.find(track);
                if (it == host.paramTracks.end()) return MMS_E_NOT_FOUND;
                const auto& rec = it->second;
                for (uint32_t c = 0; c < 4u; ++c) outValues[c] = 0.0;
                if (rec.keys.empty()) {
                    for (uint32_t c = 0; c < rec.components; ++c) outValues[c] = rec.defaultValues[c];
                    return MMS_OK;
                }
                if (frame <= double(rec.keys.front().frame)) {
                    for (uint32_t c = 0; c < rec.components; ++c) outValues[c] = rec.keys.front().values[c];
                    return MMS_OK;
                }
                if (frame >= double(rec.keys.back().frame)) {
                    for (uint32_t c = 0; c < rec.components; ++c) outValues[c] = rec.keys.back().values[c];
                    return MMS_OK;
                }
                auto upper = std::upper_bound(rec.keys.begin(), rec.keys.end(), frame,
                    [](double f, const MmsParamKeyV1& k) { return f < double(k.frame); });
                const auto& next = *upper;
                const auto& prev = *(upper - 1);
                if (prev.interpolation == MMS_PARAM_INTERP_STEP || frame == double(prev.frame)) {
                    for (uint32_t c = 0; c < rec.components; ++c) outValues[c] = prev.values[c];
                    return MMS_OK;
                }
                const double t = (frame - double(prev.frame)) / double(next.frame - prev.frame);
                for (uint32_t c = 0; c < rec.components; ++c) {
                    outValues[c] = prev.values[c] + (next.values[c] - prev.values[c]) * t;
                }
                return MMS_OK;
            });
        };
        api.writeLayerResult = [](void* p, MmsHandle track, int32_t frame, const double values[4]) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || i.stopping.load()) return MMS_E_NOT_READY;
                if (!values || frame < frame_limits::minimum || frame > frame_limits::maximum) return MMS_E_ARGUMENT;
                auto it = host.paramTracks.find(track);
                if (it == host.paramTracks.end() || it->second.owner != &i) return MMS_E_NOT_FOUND;
                auto& rec = it->second;
                for (uint32_t c = 0; c < rec.components; ++c) {
                    if (!std::isfinite(values[c])) return MMS_E_ARGUMENT;
                }
                auto kit = std::lower_bound(rec.keys.begin(), rec.keys.end(), frame,
                    [](const MmsParamKeyV1& k, int32_t f) { return k.frame < f; });
                if (kit != rec.keys.end() && kit->frame == frame) {
                    for (uint32_t c = 0; c < rec.components; ++c) kit->values[c] = values[c];
                    for (uint32_t c = rec.components; c < 4u; ++c) kit->values[c] = 0.0;
                } else {
                    if (rec.keys.size() >= kMaxParamKeysPerTrack) return MMS_E_BUSY;
                    MmsParamKeyV1 key{Header<MmsParamKeyV1>(), frame, MMS_PARAM_INTERP_LINEAR, rec.components, 0u, {0.0, 0.0, 0.0, 0.0}};
                    for (uint32_t c = 0; c < rec.components; ++c) key.values[c] = values[c];
                    rec.keys.insert(kit, key);
                }
                ++rec.revision;
                return MMS_OK;
            });
        };
        api.queryRevision = [](void* p, MmsHandle track, uint64_t* outRevision) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (!outRevision) return MMS_E_ARGUMENT;
                auto it = host.paramTracks.find(track);
                if (it == host.paramTracks.end()) return MMS_E_NOT_FOUND;
                *outRevision = it->second.revision;
                return MMS_OK;
            });
        };
        return api;
    }
    ~Impl() { StopBudgetedWorkers(); sceneEditSources->Retire(); if (wake) DestroyWindow(wake); }
    std::unique_ptr<ScopedHostSceneEditSource> EnterHostSceneEditSource(std::shared_ptr<SceneEditSourceProof> proof) {
        auto state = sceneEditSources;
        if (GetCurrentThreadId() != thread || !proof || closing || settingsTeardown ||
            !state->alive.load(std::memory_order_acquire) || state->active.load(std::memory_order_acquire) || state->preparing)
            throw std::invalid_argument("host scene edit source boundary");
        state->preparing = true;
        struct EndPreparation { bool& value; ~EndPreparation() { value = false; } } endPreparation{state->preparing};
        auto handle = nextHostSceneEditSource.load(std::memory_order_relaxed);
        for (;;) {
            if (handle >= kHostSceneEditSourceEnd) throw std::invalid_argument("host scene edit source exhausted");
            if (nextHostSceneEditSource.compare_exchange_weak(handle, handle + 1, std::memory_order_relaxed)) break;
        }
        auto wrapped = ChargedSceneEditSource<WrappedSceneEditSourceProof>(state, proof, handle);
        auto charge = SceneEditSourceCharge(sizeof(HostSceneEditSourceState), state->controlBytes);
        charge = SceneEditSourceCharge(charge, sizeof(WrappedSceneEditSourceProof));
        charge = SceneEditSourceCharge(charge, wrapped->controlBytes);
        wrapped->retainedBytes = SceneEditSourceCharge(charge, proof->RetainedBytes());
        auto scope = std::make_unique<HostSceneEditSourceScope>(state, std::move(proof), wrapped, handle);
        if (!state->alive.load(std::memory_order_acquire) || state->active.load(std::memory_order_acquire))
            throw std::invalid_argument("host scene edit source retired during preparation");
        state->wrapped = wrapped;
        state->active.store(handle, std::memory_order_release);
        return scope;
    }
    MmsResult ResolveSceneEditSource(Instance& instance, MmsHandle handle,
        std::shared_ptr<SceneEditSourceProof>& out, bool reading = false) const noexcept {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (closing || instance.stopping || !sceneEditSources->alive.load(std::memory_order_acquire)) return MMS_E_NOT_READY;
        if (!instance.trustedHostBridge) return MMS_E_UNSUPPORTED;
        const auto current = sceneEditSources->active.load(std::memory_order_acquire);
        if (!current) return reading ? MMS_E_NOT_READY : MMS_E_STALE;
        if (handle && handle != current) return MMS_E_STALE;
        auto proof = sceneEditSources->wrapped.lock();
        if (!proof) return reading ? MMS_E_NOT_READY : MMS_E_STALE;
        out = std::move(proof);
        return MMS_OK;
    }
    bool EditOrigin(const Instance& i) const noexcept {
        if (GetCurrentThreadId() != thread || closing || i.stopping || render.InCallback() || notifyingEdit || storage.InCallback() || storage.Prepared()) return false;
        return (active == 0 && registry.InvokingClient() == &i.ui) ||
            (active == 1 && runningEditTask == &i && !registry.InCallback());
    }
    bool CanInvokeEdit() const noexcept {
        return forwardingEdit && editCallOwner && EditOrigin(*editCallOwner);
    }
    template<class F> MmsResult SceneEditCall(Instance& instance, F&& call) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (closing || instance.stopping) return MMS_E_NOT_READY;
        if (editCallOwner || dispatchingDx12Postprocess || dx12Callback.client || selectingDx12Material ||
            physics_solver::Busy() || (edits && (edits->InCallback() || edits->HasPending())) ||
            !EditOrigin(instance)) return MMS_E_BUSY;
        editCallOwner = &instance;
        forwardingEdit = true;
        struct Reset {
            Impl& host;
            ~Reset() { host.forwardingEdit = false; host.editCallOwner = nullptr; }
        } reset{*this};
        return call();
    }
    static MmsResult MMS_CALL SetAccessoryAttachmentBatch(void* context, const MmsAccessoryAttachmentBatchEditV1* request) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& instance = *static_cast<Instance*>(context);
            auto& host = *instance.host;
            return host.SceneEditCall(instance, [&]() -> MmsResult {
                if (!Valid(request)) return MMS_E_ARGUMENT;
                auto copied = *request;
                if (copied.reserved || copied.count > kAccessoryAttachmentRowBudget / sizeof(MmsAccessoryAttachmentEditV1) ||
                    (copied.count && !copied.edits)) return MMS_E_ARGUMENT;
                std::vector<MmsAccessoryAttachmentEditV1> rows;
                if (copied.count) rows.assign(copied.edits, copied.edits + copied.count);
                for (const auto& row : rows) if (!Valid(&row)) return MMS_E_ARGUMENT;
                copied.edits = rows.empty() ? nullptr : rows.data();
                std::shared_ptr<SceneEditSourceProof> proof;
                if (copied.source) {
                    if (const auto result = host.ResolveSceneEditSource(instance, copied.source, proof)) return result;
                }
                return host.setSceneAccessoryAttachments(copied, proof);
            });
        });
    }
    static MmsResult MMS_CALL ReadSceneEditSource(void* context, MmsSceneEditSourceV1* out) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& instance = *static_cast<Instance*>(context);
            auto& host = *instance.host;
            if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
            if (host.closing || instance.stopping) return MMS_E_NOT_READY;
            if (!instance.trustedHostBridge) return MMS_E_UNSUPPORTED;
            if (!Valid(out)) return MMS_E_ARGUMENT;
            std::shared_ptr<SceneEditSourceProof> proof;
            if (const auto result = host.ResolveSceneEditSource(instance, 0, proof, true)) return result;
            MmsSceneEditSourceV1 candidate{Header<MmsSceneEditSourceV1>(), 0,
                MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, 0};
            if (const auto result = proof->Query(candidate)) return result;
            *out = candidate;
            return MMS_OK;
        });
    }
    template<bool Model> static MmsResult MMS_CALL ImportSceneObject(void* context, MmsString input, MmsObjectRef* imported) {
        return Boundary([&]() -> MmsResult {
            if (!context || !imported) return MMS_E_ARGUMENT;
            auto& instance = *static_cast<Instance*>(context);
            auto& host = *instance.host;
            return host.SceneEditCall(instance, [&]() -> MmsResult {
                if (!input.bytes || input.bytes > 3 * 255) return MMS_E_ARGUMENT;
                const fs::path path(Wide(String(input)));
                if (path.native().size() >= 256 || !path.is_absolute() || !path.has_filename()) return MMS_E_ARGUMENT;
                const auto extension = Lower(path.extension().native());
                if constexpr (Model) {
                    if (extension != L".pmd" && extension != L".pmx") return MMS_E_UNSUPPORTED;
                    return host.importSceneModel(path.c_str(), *imported);
                } else {
                    if (extension != L".x" && extension != L".vac" && extension != L".obj" &&
                        extension != L".fbx" && extension != L".abc") return MMS_E_UNSUPPORTED;
                    return host.importSceneAccessory(path.c_str(), *imported);
                }
            });
        });
    }
    template<class F> MmsResult EditCall(Instance& i, F&& call) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (!edits || i.stopping || closing) return MMS_E_NOT_READY;
        if (editCallOwner || edits->InCallback() || !EditOrigin(i)) return MMS_E_BUSY;
        editCallOwner = &i;
        struct Reset { Instance*& value; ~Reset() { value = nullptr; } } reset{editCallOwner};
        auto api = edits->Api(i.edit);
        return call(api);
    }
    template<class Request, class Stage>
    MmsResult StageNativeMotion(Instance& i, MmsHandle transaction, MmsHandle source,
        const Request* request, Stage stage) {
        return EditCall(i, [&](auto&) {
            if (!evaluations) return MMS_E_NOT_READY;
            return edits->StageNative(i.edit, transaction, [&](auto& change) {
                return (evaluations.get()->*stage)(i.evaluation, source, request, change);
            });
        });
    }
    template<bool Signed> static MmsResult MMS_CALL StageMotionBatch(void* context, MmsHandle transaction,
        const MmsBoneMotionBatchV1* request) noexcept {
        return Boundary([&] {
            if (!context) return MMS_E_ARGUMENT;
            auto& instance = *static_cast<Instance*>(context);
            auto& host = *instance.host;
            return host.EditCall(instance, [&](auto&) {
                return host.edits->StageNative(instance.edit, transaction, [&](auto& change) {
                    return host.evaluations->WriteMotionBatch(instance.evaluation, request, &change, Signed);
                });
            });
        });
    }
    struct PropertyGuard final : EditStageGuard {
        UiRegistry& registry;
        std::shared_ptr<PropertyRecord> record;
        std::string id;
        std::shared_ptr<const std::atomic<bool>> intent;
        PropertyGuard(UiRegistry& ui, std::shared_ptr<PropertyRecord> property,
                std::shared_ptr<const std::atomic<bool>> requested = {}):
            registry(ui), record(std::move(property)), id(String(record->desc.info.id)), intent(std::move(requested)) {}
        bool IsCurrent() const noexcept override {
            return (!intent || intent->load(std::memory_order_acquire)) &&
                registry.IsPropertyCurrent(id, record.get(), record->owner);
        }
    };
    MmsResult StageProperty(UiClient& client, MmsHandle transaction,
        const std::shared_ptr<PropertyRecord>& record, MmsObjectRef target, const MmsValue& value) {
        auto owner = std::find_if(instances.begin(), instances.end(),
            [&](const auto& instance) { return &instance->ui == &client; });
        if (owner == instances.end()) return MMS_E_NOT_READY;
        auto& instance = **owner;
        return EditCall(instance, [&](auto&) {
            const auto intent = inputRequest && inputRequest->owner == &instance && inputRequest->transaction == transaction
                ? inputRequest->intent : std::shared_ptr<const std::atomic<bool>>{};
            auto guard = std::make_shared<PropertyGuard>(registry, record, intent);
            return edits->StageProperty(instance.edit, transaction, std::move(guard),
                [&](PropertyStageToken& token) {
                    return registry.WithPropertyStage(record, transaction, [&](const PropertyStageFrame& frame) {
                        StageGrant grant{&instance, transaction, &token, &frame};
                        auto* previous = stageGrant;
                        stageGrant = &grant;
                        struct Reset { StageGrant*& slot; StageGrant* prior; ~Reset() { slot = prior; } } reset{stageGrant, previous};
                        return record->desc.stage(record->desc.context, transaction, target, &value);
                    });
                });
        });
    }
    MmsResult JoinEdit(Instance& instance, MmsHandle transaction, const MmsTransactionParticipantV1* participant) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (!edits || instance.stopping || closing) return MMS_E_NOT_READY;
        if (stageGrant && stageGrant->owner == &instance && stageGrant->transaction == transaction &&
            editCallOwner == &instance && !notifyingEdit && !storage.InCallback() && !storage.Prepared() &&
            registry.IsPropertyStageCurrent(*stageGrant->frame))
            return edits->JoinPropertyStage(*stageGrant->token, instance.edit, participant);
        return EditCall(instance, [&](auto& api) { return api.join(api.context, transaction, participant); });
    }
    MmsResult InputReadRevision(UiClient& client, uint64_t& revision) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        const auto owner = std::find_if(instances.begin(), instances.end(),
            [&](const auto& instance) { return &instance->ui == &client; });
        if (owner == instances.end() || !edits || !editHost || closing || (*owner)->stopping || client.stopping)
            return MMS_E_NOT_READY;
        // Pure query only. Capturing a draft never acquires an edit gate or
        // grants the property read callback the command's edit authority.
        return editHost->Revision(revision);
    }
    MmsResult InputEdit(UiClient& client, const PropertyInputSnapshot& snapshot, const MmsValue& value) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        const auto owner = std::find_if(instances.begin(), instances.end(),
            [&](const auto& instance) { return &instance->ui == &client; });
        if (owner == instances.end() || !edits || closing || (*owner)->stopping) return MMS_E_NOT_READY;
        auto& instance = **owner;
        if (!EditOrigin(instance)) return MMS_E_BUSY;
        const auto intent = snapshot.intent;
        const auto intended = [&]() noexcept { return !intent || intent->load(std::memory_order_acquire); };
        auto api = EditApi(instance); auto ui = registry.Api(instance.ui);
        MmsHandle transaction = 0; bool committed = false;
        struct Cancel {
            MmsEditApiV1& api; MmsHandle& transaction; bool& committed;
            ~Cancel() { if (transaction && !committed) api.cancel(api.context, transaction); }
        } cancel{api, transaction, committed};
        const auto current = [&]() -> MmsResult {
            if (!intended() || !registry.IsPropertyInputCurrent(snapshot)) return MMS_E_STALE;
            PropertyInputSnapshot fresh;
            const auto captured = registry.CapturePropertyInput(snapshot.elementId, fresh);
            if (!intended()) return MMS_E_STALE;
            if (captured) return captured;
            if (!fresh.editable) return MMS_E_NOT_READY;
            return registry.IsPropertyInputCurrent(snapshot) && fresh.sceneRevision == snapshot.sceneRevision &&
                fresh.value.Equals(snapshot.value) ? MMS_OK : MMS_E_STALE;
        };
        if (const auto result = current()) return result;
        const auto& info = snapshot.property->desc.info;
        const auto label = info.label.bytes ? info.label : info.id;
        if (const auto result = api.begin(api.context, label, snapshot.sceneRevision, &transaction)) return result;
        if (const auto result = current()) return result;
        InputRequest request{&instance, transaction, intent};
        auto* previous = inputRequest; inputRequest = &request;
        struct ResetRequest {
            InputRequest*& value; InputRequest* previous;
            ~ResetRequest() { value = previous; }
        } resetRequest{inputRequest, previous};
        if (const auto result = ui.stageProperty(ui.context, transaction, Text(snapshot.propertyId), {}, &value)) return result;
        if (const auto result = current()) return result;
        if (const auto result = api.prepare(api.context, transaction)) return result;
        if (const auto result = current()) return result;
        PropertyNotificationQueue::Reservation notification;
        if (const auto result = pendingPropertyChanges.Prepare(snapshot.propertyId, notification)) return result;
        const auto result = api.commit(api.context, transaction);
        committed = result == MMS_OK;
        if (result == MMS_OK) {
            uint64_t revision = snapshot.sceneRevision;
            if (editHost) {
                uint64_t current = 0;
                if (Boundary([&] { return editHost->Revision(current); }) == MMS_OK && current) revision = current;
            }
            if (!revision) revision = registry.Revision();
            pendingPropertyChanges.Publish(notification, revision);
            WakePropertyChanges();
        }
        return result;
    }
    void CancelFailedEdit(Instance& i) noexcept {
        if (!edits) return;
        const auto result = Boundary([&] { return edits->CancelOwned(i.edit); });
        if (result) try { Write(i.ui.id + ": failed callback edit cancellation returned " + std::to_string(result)); } catch (...) {}
    }
    void EditPublished() noexcept {
        if (!editPublished) return;
        notifyingEdit = true;
        struct Reset { bool& value; ~Reset() { value = false; } } reset{notifyingEdit};
        if (Boundary([&] { editPublished(); return MMS_OK; }))
            try { Write("edit publication observer failed; committed history retained"); } catch (...) {}
    }
    MmsEditApiV1 EditApi(Instance& i) {
        MmsEditApiV1 api{Header<MmsEditApiV1>(), &i};
        api.begin = [](void* p, MmsString label, uint64_t revision, MmsHandle* out) {
            return Boundary([&] { auto& i = *static_cast<Instance*>(p); return i.host->EditCall(i,
                [&](auto& a) { return a.begin(a.context, label, revision, out); }); });
        };
        api.join = [](void* p, MmsHandle tx, const MmsTransactionParticipantV1* participant) {
            return Boundary([&] { auto& i = *static_cast<Instance*>(p); return i.host->JoinEdit(i, tx, participant); });
        };
        api.prepare = [](void* p, MmsHandle tx) {
            return Boundary([&] { auto& i = *static_cast<Instance*>(p); return i.host->EditCall(i,
                [&](auto& a) { return a.prepare(a.context, tx); }); });
        };
        api.commit = [](void* p, MmsHandle tx) {
            return Boundary([&] { auto& i = *static_cast<Instance*>(p); const auto result = i.host->EditCall(i,
                [&](auto& a) { return a.commit(a.context, tx); });
                if (!result) i.host->EditPublished(); return result; });
        };
        api.cancel = [](void* p, MmsHandle tx) {
            Boundary([&] { auto& i = *static_cast<Instance*>(p); return i.host->EditCall(i,
                [&](auto& a) { a.cancel(a.context, tx); return MMS_OK; }); });
        };
        api.undo = [](void* p) { return Boundary([&] { auto& i = *static_cast<Instance*>(p);
            const auto result = i.host->EditCall(i, [&](auto& a) { return a.undo(a.context); });
            if (!result) i.host->EditPublished(); return result; }); };
        api.redo = [](void* p) { return Boundary([&] { auto& i = *static_cast<Instance*>(p);
            const auto result = i.host->EditCall(i, [&](auto& a) { return a.redo(a.context); });
            if (!result) i.host->EditPublished(); return result; }); };
        return api;
    }
    MmsResult AttachEditHost(EditHost& host) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (active || render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared()) return MMS_E_BUSY;
        if (loadAttempted || closing || edits) return MMS_E_CONFLICT;
        auto bridge = std::make_unique<EditBridge>(*this, host);
        auto store = std::make_unique<EditStore>(*bridge, storage);
        editHost = std::move(bridge); edits = std::move(store); return MMS_OK;
    }
    MmsResult DetachEditHost() {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (active || render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            editCallOwner || (edits && edits->InCallback())) return MMS_E_BUSY;
        if (!edits) return MMS_OK;
        const auto result = edits->CancelPending();
        if (result) return result;
        for (const auto& i : instances) { i->edit.stopping = true; i->edit.store = nullptr; }
        edits.reset(); editHost.reset(); return result;
    }
    static LRESULT CALLBACK Window(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) { self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams); SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self)); }
        if (self && (message == kDrain || (message == WM_TIMER && wp == kTaskRetry))) {
            KillTimer(hwnd, kTaskRetry);
            Boundary([&] { self->Drain(); return MMS_OK; });
            self->RetryTasks();
            return 0;
        }
        if (self && (message == kRefreshDrain || (message == WM_TIMER && wp == kRefreshRetry))) {
            KillTimer(hwnd, kRefreshRetry);
            const auto result = Boundary([&] { self->DrainRefresh(); return MMS_OK; });
            if (result) self->registry.Refresh().FailPending(result);
            if (!self->closing && self->registry.Refresh().Pending() && !SetTimer(hwnd, kRefreshRetry, 16, nullptr))
                self->registry.Refresh().FailPending(MMS_E_FAILED);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }
    void Write(const std::string& text) noexcept { try { if (log) log(text); } catch (...) {} }
    MmsResult SavePreferences() {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (active || render.InCallback() || registry.InCallback() || closing) return MMS_E_BUSY;
        const auto result = preferences.Save(registry);
        if (result && result != preferencesError) Write("UI preferences save refused result=" + std::to_string(result));
        preferencesError = result; return result;
    }
    MmsResult SettingsAccess(const Instance& i, bool write) const noexcept {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (!globalSettings || i.settingsManifestId.empty()) return MMS_E_NOT_FOUND;
        if (settingsTeardown || closing || i.stopping) return MMS_E_NOT_READY;
        if (active != 1 || render.InCallback() || registry.InCallback() || storage.InCallback() ||
            storage.Prepared() || editCallOwner || notifyingEdit || (edits && edits->InCallback()))
            return MMS_E_BUSY;
        if (i.started && runningEditTask == &i) return MMS_OK;
        if (!write && settingsStartupOwner == &i) return MMS_OK;
        return MMS_E_BUSY;
    }
    static MmsResult SettingsResult(system_settings::PluginResult result) noexcept {
        using Result = system_settings::PluginResult;
        switch (result) {
        case Result::Ok: return MMS_OK;
        case Result::Missing: return MMS_E_NOT_FOUND;
        case Result::Invalid: return MMS_E_ARGUMENT;
        case Result::Busy: return MMS_E_BUSY;
        case Result::Conflict: return MMS_E_CONFLICT;
        case Result::Limit: return MMS_E_MEMORY;
        case Result::Corrupt: case Result::Io: return MMS_E_FAILED;
        }
        return MMS_E_FAILED;
    }
    MmsSettingsApiV1 SettingsApi(Instance& i) {
        return {Header<MmsSettingsApiV1>(), &i,
            [](void* p, char* buffer, uint64_t capacity, uint64_t* outBytes) {
                return Boundary([&]() -> MmsResult {
                    if (!p || !outBytes || (!buffer && capacity)) return MMS_E_ARGUMENT;
                    auto& i = *static_cast<Instance*>(p);
                    if (const auto result = i.host->SettingsAccess(i, false)) return result;
                    std::string value;
                    const auto result = SettingsResult(i.host->globalSettings->ReadPlugin(i.settingsManifestId, value));
                    if (result != MMS_OK) return result;
                    if (buffer && capacity < value.size()) {
                        *outBytes = value.size();
                        return MMS_E_MEMORY;
                    }
                    if (buffer) std::memcpy(buffer, value.data(), value.size());
                    *outBytes = value.size();
                    return MMS_OK;
                });
            },
            [](void* p, MmsString expected, MmsString patch) {
                return Boundary([&]() -> MmsResult {
                    if (!p || (expected.data == nullptr) != (expected.bytes == 0) ||
                        expected.bytes > MMS_SETTINGS_MAX_JSON_BYTES || !patch.data || !patch.bytes ||
                        patch.bytes > MMS_SETTINGS_MAX_JSON_BYTES) return MMS_E_ARGUMENT;
                    auto& i = *static_cast<Instance*>(p);
                    if (const auto result = i.host->SettingsAccess(i, true)) return result;
                    return SettingsResult(i.host->globalSettings->CompareMergePlugin(i.settingsManifestId,
                        expected.data ? std::string_view(expected.data, static_cast<size_t>(expected.bytes)) : std::string_view{},
                        {patch.data, static_cast<size_t>(patch.bytes)}));
                });
            }};
    }
    template<class F> MmsResult StartCallback(Instance& i, F&& callback) {
        ++active;
        settingsStartupOwner = &i;
        const auto result = Boundary(std::forward<F>(callback));
        settingsStartupOwner = nullptr;
        --active;
        return result;
    }
    static MmsResult PhysicsAccess(const Instance& client) noexcept {
        if (GetCurrentThreadId() != client.host->thread) return MMS_E_THREAD;
        if (client.host->closing || client.stopping) return MMS_E_NOT_READY;
        return MMS_OK;
    }
#if !MMD_ORIGINAL_PROFILE
    template<auto Method, class... Args>
    static MmsResult MMS_CALL SimulationCall(void* context, Args... args) noexcept {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Instance*>(context);
            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
            return (client.host->simulation.*Method)(&client, args...);
        });
    }
    static physics_simulation::ReadFrame SimulationFrame(Instance& client, MmsHandle frame) {
        return [&client, frame](uint64_t generation, uint64_t revision, const physics_simulation::FrameVisitor& visit) {
            return client.host->evaluations->UsePhysicsFrame(client.evaluation, frame, generation, revision, visit);
        };
    }
    template<bool driveBones>
    static MmsResult MMS_CALL SimulationTickFromFrame(void* context, MmsHandle domain, MmsHandle frame,
        const MmsPhysicsSimulationTickV1* drives) noexcept {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Instance*>(context);
            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
            return client.host->simulation.TickFromFrame(&client, domain, drives, driveBones, SimulationFrame(client, frame));
        });
    }
    static MmsResult MMS_CALL SimulationReadBoneSeed(void* context, MmsHandle domain, uint32_t state,
        MmsHandle frame, uint32_t model, uint32_t bone, MmsPhysicsSimulationBoneSeedV1* out) noexcept {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Instance*>(context);
            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
            return client.host->simulation.ReadBoneSeed(&client, domain, state, model, bone, out,
                SimulationFrame(client, frame));
        });
    }
    static MmsResult MMS_CALL SimulationEvaluatePose(void* context, MmsHandle domain, uint32_t state,
        const MmsEvaluationFrameQueryV1* query, MmsHandle* out) noexcept {
        return Boundary([&]() -> MmsResult {
            if (!context || !query || !out) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Instance*>(context);
            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
            physics_simulation::PoseInputs inputs;
            const auto status = client.host->simulation.CopyPoseInputs(&client, domain, state, inputs);
            if (status != MMS_OK) return status;
            return client.host->evaluations->EvaluatePhysicsFrame(client.evaluation, query, out, inputs);
        });
    }
    static MmsResult MMS_CALL SimulationReadBakedBoneKey(void* context, MmsHandle frame,
        uint32_t model, uint32_t bone, MmsBoneMotionKeyV1* out) noexcept {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Instance*>(context);
            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
            return client.host->evaluations->ReadBakedBoneKey(client.evaluation, frame, model, bone, out);
        });
    }
    static MmsResult MMS_CALL SimulationSubmitBake(void* context, MmsHandle domain,
        const MmsPhysicsBakeRequestV1* query, MmsHandle* out) noexcept {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& client = *static_cast<Instance*>(context);
            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
            auto& host = *client.host;
            if (!host.evaluations) return MMS_E_NOT_READY;
            return host.simulation.SubmitBake(&client, domain, query, out, *host.evaluations, client.evaluation);
        });
    }
#endif
    MmsResult SetViewportPass(Instance& client, Instance*& slot, Instance* other,
                              MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (closing || client.stopping) return MMS_E_NOT_READY;
        if (bool(record) != bool(retire)) return MMS_E_ARGUMENT;
        if (dx12Video.generation || dispatchingDx12Postprocess) return MMS_E_BUSY;
        if (slot && slot != &client) return MMS_E_BUSY;
        if (other == &client) return MMS_E_BUSY;
        client.dx12Record = record;
        client.dx12Retire = retire;
        client.dx12User = user;
        slot = record ? &client : nullptr;
        if (dx12ViewportProjectChanged)
            Boundary([&] { dx12ViewportProjectChanged(false); return MMS_OK; });
        return MMS_OK;
    }

    static bool LayerNameEquals(const char* a, const char* b) noexcept {
        if (!a || !b) return false;
        for (size_t i = 0; i < MMS_DX12_FRAME_LAYER_NAME_MAX; ++i) {
            const unsigned char ca = static_cast<unsigned char>(a[i]);
            const unsigned char cb = static_cast<unsigned char>(b[i]);
            const unsigned char la = (ca >= 'A' && ca <= 'Z') ? static_cast<unsigned char>(ca - 'A' + 'a') : ca;
            const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<unsigned char>(cb - 'A' + 'a') : cb;
            if (la != lb) return false;
            if (ca == '\0') return true;
        }
        return false;
    }

    void RetireDx12LayerProducer(Instance& client) noexcept {
        const auto generation = std::exchange(client.dx12LayerProducerGeneration, uint64_t{});
        if (!generation || !client.dx12LayerProducerRetire) return;
        ++active;
        Boundary([&] {
            client.dx12LayerProducerRetire(client.dx12LayerProducerUser, generation);
            return MMS_OK;
        });
        --active;
    }

    MmsResult SetLayerProducer(Instance& client, int32_t order,
                               MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) noexcept {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (closing || client.stopping) return MMS_E_NOT_READY;
        if (bool(record) != bool(retire)) return MMS_E_ARGUMENT;
        if (dx12Callback.client || dispatchingDx12Postprocess) return MMS_E_BUSY;
        const bool replaced = record != client.dx12LayerProducer || retire != client.dx12LayerProducerRetire ||
            user != client.dx12LayerProducerUser;
        if (replaced) RetireDx12LayerProducer(client);
        client.dx12LayerProducer = record;
        client.dx12LayerProducerRetire = retire;
        client.dx12LayerProducerUser = record ? user : nullptr;
        client.dx12LayerProducerOrder = order;
        if (dx12ViewportProjectChanged)
            Boundary([&] { dx12ViewportProjectChanged(false); return MMS_OK; });
        return MMS_OK;
    }

    MmsResult PublishLayer(Instance& client, const MmsDx12ViewportFrameV1* frame,
                           const MmsDx12FrameLayerV1* layer) noexcept {
        if (!frame || !layer) return MMS_E_ARGUMENT;
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (dx12Callback.client != &client || dx12Callback.frame != frame) return MMS_E_NOT_READY;
        if (layer->h.size != sizeof(MmsDx12FrameLayerV1) || layer->h.major != 1 || layer->h.minor != 0)
            return MMS_E_VERSION;
        if (!layer->color || !layer->width || !layer->height ||
            layer->blendMode > MMS_DX12_LAYER_BLEND_DEPTH_COMPOSITE)
            return MMS_E_ARGUMENT;
        size_t nameLen = 0;
        while (nameLen < MMS_DX12_FRAME_LAYER_NAME_MAX && layer->name[nameLen] != '\0') ++nameLen;
        if (nameLen == 0 || nameLen >= MMS_DX12_FRAME_LAYER_NAME_MAX) return MMS_E_ARGUMENT;
        if (frame->retain) {
            if (const MmsResult r = frame->retain(frame->lifetime, layer->color); r != MMS_OK) return r;
            if (layer->depth) {
                if (const MmsResult r = frame->retain(frame->lifetime, layer->depth); r != MMS_OK) return r;
            }
        }
        MmsDx12FrameLayerV1 copy = *layer;
        copy.h = MmsHeader{sizeof(MmsDx12FrameLayerV1), 1, 0};
        for (auto& existing : dx12FrameLayers) {
            if (LayerNameEquals(existing.name, copy.name)) {
                existing = copy;
                return MMS_OK;
            }
        }
        if (dx12FrameLayers.size() >= MMS_DX12_FRAME_LAYER_MAX) return MMS_E_BUSY;
        dx12FrameLayers.push_back(copy);
        return MMS_OK;
    }

    void RetireDx12Postprocess(Instance& client) noexcept {
        const auto generation = std::exchange(client.dx12PostprocessGeneration, uint64_t{});
        if (!generation) return;
        dispatchingDx12Postprocess = true;
        ++active;
        Boundary([&] {
            client.dx12PostprocessRetire(client.dx12PostprocessUser, generation);
            return MMS_OK;
        });
        --active;
        dispatchingDx12Postprocess = false;
    }

    static bool AcceptsPostprocess(const Instance& client, uint32_t mode) noexcept {
        return client.started && !client.stopping && client.dx12Postprocess &&
            (mode ? (client.dx12PostprocessExportModes & mode) != 0 :
                    (client.dx12PostprocessFlags & MMS_DX12_POSTPROCESS_PREVIEW) != 0);
    }

    void CollectPostprocess(uint32_t mode, std::vector<Instance*>& clients) {
        clients.clear();
        for (const auto& client : instances)
            if (AcceptsPostprocess(*client, mode)) clients.push_back(client.get());
        std::stable_sort(clients.begin(), clients.end(), [](const auto* a, const auto* b) {
            return a->dx12PostprocessOrder < b->dx12PostprocessOrder;
        });
    }

    static MmsResult SetDx12Postprocess(void* context, int32_t order, uint32_t flags, uint32_t modes,
        MmsDx12PostprocessRecordV1 record, MmsDx12PostprocessRetireV1 retire, void* user, uint32_t minor) noexcept {
        if (!context || bool(record) != bool(retire) || bool(record) != bool(flags || modes) ||
            (flags & ~MMS_DX12_POSTPROCESS_PREVIEW) || (modes & ~kDx12VideoExportModes)) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.dispatchingDx12Postprocess || host.dx12Callback.client || host.selectingDx12Material ||
            ((client.dx12PostprocessExportModes | modes) & host.dx12Video.mode))
            return MMS_E_BUSY;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        const bool replaced = record != client.dx12Postprocess || retire != client.dx12PostprocessRetire ||
            user != client.dx12PostprocessUser;
        const bool previewWithdrawn = (client.dx12PostprocessFlags & MMS_DX12_POSTPROCESS_PREVIEW) &&
            !(flags & MMS_DX12_POSTPROCESS_PREVIEW);
        if (replaced || previewWithdrawn)
            host.RetireDx12Postprocess(client);
        if (replaced) {
            client.dx12Postprocess = record;
            client.dx12PostprocessRetire = retire;
            client.dx12PostprocessUser = record ? user : nullptr;
        }
        client.dx12PostprocessOrder = order;
        client.dx12PostprocessFlags = flags;
        client.dx12PostprocessExportModes = modes;
        client.dx12PostprocessMinor = minor;
        if (host.dx12MaterialRedraw)
            Boundary([&] { host.dx12MaterialRedraw(); return MMS_OK; });
        return MMS_OK;
    }

    Instance* ActiveViewportPass() const noexcept { return dx12Preview ? dx12Preview : dx12Pass; }

    MmsResult InvokeViewport(Instance* client, MmsDx12ViewportRecordV1 record, void* user,
        const MmsDx12ViewportFrameV1& frame, const MmsDx12EffectClocksV1& clocks,
        const Dx12SceneTargetSink* targets = nullptr, const MmsSpan* styles = nullptr,
        const MmsSpan* materialShadows = nullptr, const MmsDx12SceneTargetsV1* outputs = nullptr,
        const MmsSpan* postprocessImages = nullptr, const MmsDx12VideoSampleInfoV1* video = nullptr) noexcept {
        const auto previous = dx12Callback;
        dx12Callback = {client, &frame, &clocks, targets, styles, materialShadows, outputs, postprocessImages, video};
        if (video) dx12Video.called = true;
        Dx12ReadbackHost::Callback readback(client->readback, frame.commands);
        ++active;
        const auto result = Boundary([&] { return record(user, &frame); });
        --active;
        dx12Callback = previous;
        return result;
    }

    template<bool Instance::*Enabled>
    static MmsResult MMS_CALL SetDx9SceneCapture(void* context, uint32_t enabled) {
        if (!context || enabled > 1) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        if (client.dx9FrameActive || (client.dx9SceneContext &&
            (client.dx9FrameLifecycle || Enabled == &Instance::dx9FrameLifecycle ||
            Enabled == &Instance::dx9EffectInputs || Enabled == &Instance::dx9SceneMaterialNames))) return MMS_E_BUSY;
        client.*Enabled = enabled != 0;
        return MMS_OK;
    }

    static bool AcceptsDx9ScenePhase(const Instance& client, uint32_t phase) noexcept {
        if (!client.dx9Scene) return false;
        if (client.dx9FrameLifecycle)
            return phase == MMS_DX9_SCENE_CAPTURE_FRAME ||
                phase == MMS_DX9_SCENE_GEOMETRY_BEGIN || phase == MMS_DX9_SCENE_FRAME_FINISH;
        if (phase >= MMS_DX9_SCENE_GEOMETRY_BEGIN) return false;
        if (phase == MMS_DX9_SCENE_CAPTURE_FRAME) return client.dx9SceneFrameCapture;
        if (phase == MMS_DX9_SCENE_CAPTURE_CARRIERS) return client.dx9SceneCarrierCapture;
        return true;
    }

    template<uint32_t minor>
    static MmsResult MMS_CALL SetDx9MaterialRecorder(void* context, MmsDx9MaterialRecordV1 record, void* user) {
        if (!context) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        if (client.dx9FrameActive || (client.dx9FrameLifecycle && client.dx9SceneContext)) return MMS_E_BUSY;
        client.dx9Record = record;
        client.dx9User = record ? user : nullptr;
        client.dx9MaterialMinor = record ? minor : 0;
        return MMS_OK;
    }

    static MmsResult MMS_CALL SetDx9BackgroundRecorder(void* context, MmsDx9BackgroundRecordV1 record, void* user) {
        if (!context) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        if (client.dx9FrameActive || client.dx9SceneContext) return MMS_E_BUSY;
        client.dx9Background = record;
        client.dx9BackgroundUser = record ? user : nullptr;
        return MMS_OK;
    }

    static MmsResult MMS_CALL SetDx9ClearRecorder(void* context, MmsDx9ClearRecordV1 record, void* user) {
        if (!context) return MMS_E_ARGUMENT;
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        if ((host.active && host.settingsStartupOwner != &client) || client.dx9FrameActive) return MMS_E_BUSY;
        client.dx9Clear = record;
        client.dx9ClearUser = record ? user : nullptr;
        return MMS_OK;
    }

    MmsResult Query(Instance& i, MmsString name, uint32_t major, uint32_t minor, uint32_t bytes, void* out) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        const auto id = String(name);
        if (id == MMS_DX12_READBACK_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, Dx12ReadbackHost::Get().Api(i.readback));
        }
        if (id == MMS_MESH_EXPORT_SERVICE && evaluations && evaluations->SupportsMeshExport()) {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, evaluations->MeshExportApi(i.evaluation));
        }
        if (id == MMS_PROJECT_EFFECTS_SERVICE) {
            const MmsProjectEffectsApiV1 api{Header<MmsProjectEffectsApiV1>(), &i,
                [](void* context, const MmsProjectEffectsProviderV1* provider) -> MmsResult {
                    return Boundary([&]() -> MmsResult {
                        auto& client = *static_cast<Instance*>(context);
                        auto& host = *client.host;
                        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                        if (!provider) {
                            if (host.active && !client.stopping) return MMS_E_BUSY;
                            client.projectEffectsId = 0;
                            client.projectEffects = {};
                            return MMS_OK;
                        }
                        if (host.closing || client.stopping || client.started) return MMS_E_NOT_READY;
                        if (!Valid(provider) || !provider->state || !provider->freeze || !provider->committed ||
                            !provider->projectPathChanged) return MMS_E_ARGUMENT;
                        for (const auto& instance : host.instances)
                            if (instance->projectEffectsId) return MMS_E_CONFLICT;
                        static std::atomic<uint64_t> next{1};
                        client.projectEffectsId = next.fetch_add(1, std::memory_order_relaxed);
                        client.projectEffects = *provider;
                        return MMS_OK;
                    });
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX9_EXPORT_CONTEXT_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx9ExportContextApiV1 api{Header<MmsDx9ExportContextApiV1>(), &i,
                [](void* context, MmsDx9ExportContextV1* out) -> MmsResult {
                    if (!context || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<const Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
                    if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                    if (!client.dx9SceneContext || host.active != 1 || host.closing || client.stopping)
                        return MMS_E_NOT_READY;
                    *out = *client.dx9SceneContext;
                    return MMS_OK;
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX9_VALIDATION_CONTEXT_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx9ValidationContextApiV1 api{Header<MmsDx9ValidationContextApiV1>(), &i,
                [](void* context, const MmsDx9ValidationRequestV1* request,
                    MmsDx9ValidationCallbackV1 callback, void* user) -> MmsResult {
                    return Boundary([&]() -> MmsResult {
                        if (!context || !request || !callback) return MMS_E_ARGUMENT;
                        auto& client = *static_cast<Instance*>(context);
                        auto& host = *client.host;
                        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                        if (request->h.size < sizeof(*request) || request->reserved) return MMS_E_ARGUMENT;
                        if (request->h.major != 1 || request->h.minor != 0) return MMS_E_VERSION;
                        if (request->stateSource != MMS_DX9_VALIDATION_SOURCE_CURRENT_DEVICE) return MMS_E_NOT_READY;
                        if (host.closing || client.stopping || host.deviceLost || host.render.DeviceLossPending() ||
                            !host.dx9ValidationProvider) return MMS_E_NOT_READY;
                        if (host.dx9ValidationActive) return MMS_E_BUSY;
                        MmsDx9ValidationContextV1 current{Header<MmsDx9ValidationContextV1>()};
                        auto result = host.dx9ValidationProvider(current);
                        if (result != MMS_OK) return result;
                        if (current.h.size < sizeof(current) || current.h.major != 1 || current.h.minor != 0 ||
                            current.reserved || !current.device || !current.deviceGeneration ||
                            current.stateSource != MMS_DX9_VALIDATION_SOURCE_CURRENT_DEVICE ||
                            !current.viewport.Width || !current.viewport.Height) return MMS_E_NOT_READY;
                        if (request->expectedDeviceGeneration &&
                            request->expectedDeviceGeneration != current.deviceGeneration) return MMS_E_STALE;
                        Microsoft::WRL::ComPtr<IUnknown> effect = current.stockEffect;
                        Dx9ValidationState saved;
                        result = saved.Capture(current.device);
                        if (result != MMS_OK) return result;
                        const auto epoch = host.deviceEventRevision;
                        host.dx9ValidationActive = true;
                        ++host.active;
                        struct Scope {
                            Impl& host;
                            ~Scope() { --host.active; host.dx9ValidationActive = false; }
                        } scope{host};
                        result = Boundary([&] { return callback(user, &current); });
                        const auto restored = saved.Restore();
                        if (restored != MMS_OK) return restored;
                        MmsDx9ValidationContextV1 after{Header<MmsDx9ValidationContextV1>()};
                        if (host.deviceEventRevision != epoch || host.dx9ValidationProvider(after) != MMS_OK ||
                            after.device != current.device || after.deviceGeneration != current.deviceGeneration ||
                            after.stockEffect != current.stockEffect) return MMS_E_STALE;
                        return result;
                    });
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX9_MATERIAL_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx9MaterialApiV1 api{Header<MmsDx9MaterialApiV1>(), &i,
                SetDx9MaterialRecorder<4>, SetDx9BackgroundRecorder, SetDx9ClearRecorder};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX9_SCENE_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx9SceneApiV1 api{Header<MmsDx9SceneApiV1>(), &i,
                [](void* context, MmsDx9SceneRecordV1 record, void* user) -> MmsResult {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (client.dx9FrameActive || (client.dx9FrameLifecycle && client.dx9SceneContext)) return MMS_E_BUSY;
                    client.dx9Scene = record;
                    client.dx9SceneUser = record ? user : nullptr;
                    if (!record) {
                        client.dx9SceneFrameCapture = client.dx9SceneCarrierCapture = false;
                        client.dx9FrameLifecycle = false;
                        client.dx9EffectInputs = false;
                        client.dx9SceneMaterialNames = false;
                    }
                    return MMS_OK;
                },
                SetDx9SceneCapture<&Instance::dx9SceneFrameCapture>,
                SetDx9SceneCapture<&Instance::dx9SceneCarrierCapture>,
                SetDx9SceneCapture<&Instance::dx9FrameLifecycle>,
                SetDx9SceneCapture<&Instance::dx9EffectInputs>,
                SetDx9SceneCapture<&Instance::dx9SceneMaterialNames>};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_VIEWPORT_BACKEND_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (!setViewportBackend) return MMS_E_UNSUPPORTED;
            const MmsViewportBackendApiV1 api{Header<MmsViewportBackendApiV1>(), &i,
                [](void* context, MmsViewportBackendPreferenceV1* out) -> MmsResult {
                    if (!context) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    return QueryViewportBackendPreference(out);
                },
                [](void* context, uint32_t preferDx9) -> MmsResult {
                    if (!context || preferDx9 > 1) return MMS_E_ARGUMENT;
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Callback.client || host.dx12Video.generation || host.selectingDx12Material ||
                        host.dispatchingDx12Postprocess ||
                        host.render.InCallback()) return MMS_E_BUSY;
                    if (preferDx9 && !client.dx9Record) return MMS_E_UNSUPPORTED;
                    return Boundary([&] { return host.setViewportBackend(preferDx9 != 0); });
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX12_POSTPROCESS_SERVICE) {
#if defined(MMD_ENABLE_DX12) && MMD_ENABLE_DX12
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx12PostprocessApiV1 api{Header<MmsDx12PostprocessApiV1>(), &i,
                [](void* context, int32_t order, MmsDx12PostprocessRecordV1 record,
                   MmsDx12PostprocessRetireV1 retire, void* user) -> MmsResult {
                    return SetDx12Postprocess(context, order, record ? MMS_DX12_POSTPROCESS_PREVIEW : 0,
                        0, record, retire, user, 0);
                },
                [](void* context, int32_t order, uint32_t flags, uint32_t modes, MmsDx12PostprocessRecordV1 record,
                   MmsDx12PostprocessRetireV1 retire, void* user) -> MmsResult {
                    return SetDx12Postprocess(context, order, flags, modes, record, retire, user, 0);
                },
                [](void* context, MmsDx12PostprocessModesV1* modes) -> MmsResult {
                    if (!context || !modes) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    if (GetCurrentThreadId() != client.host->thread) return MMS_E_THREAD;
                    if (client.host->closing || client.stopping) return MMS_E_NOT_READY;
                    *modes = {kDx12VideoExportModes, client.dx12PostprocessExportModes, client.dx12PostprocessFlags, 0};
                    return MMS_OK;
                }};
            return Table(major, minor, bytes, out, api);
#else
            return MMS_E_UNSUPPORTED;
#endif
        }
        if (id == "mms.ui.catalog") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.Catalog().Api(i.ui));
        }
        if (id == "mms.ui") return Table(major, minor, bytes, out, registry.Api(i.ui));
        if (id == "mms.ui.surface") return Table(major, minor, bytes, out, registry.SurfaceApi(i.ui));
        if (id == "mms.ui.layout.session") return Table(major, minor, bytes, out, registry.LayoutSessionApi(i.ui));
        if (id == "mms.ui.layout") return Table(major, minor, bytes, out, registry.LayoutApi(i.ui));
        if (id == "mms.events") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, EventApi(i));
        }
        if (id == "mms.tasks") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, TaskApi(i));
        }
        if (id == "mms.ui.style") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, StyleApi(i));
        }
        if (id == "mms.ui.canvas") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, CanvasApi(i));
        }
        if (id == "mms.animation.time") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, AnimationTimeApi(i));
        }
        if (id == "mms.scene.topology") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, TopologyApi(i));
        }
        if (id == "mms.data.schema") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, SchemaDataApi(i));
        }
        if (id == "mms.formats") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, FormatRegistryApi(i));
        }
        if (id == "mms.compute.deformer") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, ComputeDeformerApi(i));
        }
        if (id == "mms.animation.layers") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, AnimationLayerApi(i));
        }
        if (id == "mms.compute.parameters") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, ParameterTrackApi(i));
        }
        if (id == "mms.ui.refresh") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.Refresh().Api(i.refresh));
        }
        if (id == "mms.ui.refresh.bind") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.Refresh().Bindings().Api(i.refresh));
        }
        if (id == "mms.ui.refresh.subscribe") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.Refresh().Bindings().SubscriptionApi(i.refresh));
        }
        if (id == "mms.ui.refresh.property") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.Refresh().PropertyRefresh().Api(i.refresh));
        }
        if (id == "mms.ui.refresh.dependencies") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.Refresh().DependencyApi(i.refresh));
        }
        if (id == "mms.ui.refresh.state") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, registry.StateContentApi(i.ui));
        }
        if (id == "mms.render.image") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, images.Api(i.images));
        }
#if !MMD_ORIGINAL_PROFILE
        if (id == MMS_PHYSICS_SIMULATION_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            using Store = physics_simulation::Store;
            const MmsPhysicsSimulationApiV1 api{{sizeof(MmsPhysicsSimulationApiV1), 1, 0}, &i,
                &SimulationCall<&Store::Capabilities>, &SimulationCall<&Store::Create>,
                &SimulationCall<&Store::Tick>, &SimulationCall<&Store::Reset>,
                &SimulationCall<&Store::Commit>, &SimulationCall<&Store::Discard>,
                &SimulationCall<&Store::Describe>, &SimulationCall<&Store::Read>,
                &SimulationCall<&Store::Destroy>,
                [](void* context, const MmsPhysicsSimulationConfigV1* cfg, MmsHandle* result) -> MmsResult {
                    return Boundary([&]() -> MmsResult {
                        if (!context) return MMS_E_ARGUMENT;
                        auto& client = *static_cast<Instance*>(context);
                        if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
                        auto& host = *client.host;
                        if (!host.captureSimulation) return MMS_E_UNSUPPORTED;
                        return host.simulation.CreateFromProject(&client, cfg, result, host.captureSimulation);
                    });
                },
                &SimulationCall<&Store::DescribeProject>, &SimulationCall<&Store::ReadBinding>,
                &SimulationTickFromFrame<false>, &SimulationTickFromFrame<true>,
                &SimulationReadBoneSeed, &SimulationEvaluatePose, &SimulationReadBakedBoneKey,
                &SimulationCall<&Store::BakeCapabilities>, &SimulationSubmitBake,
                &SimulationCall<&Store::QueryBake>, &SimulationCall<&Store::CancelBake>,
                &SimulationCall<&Store::ReadBakeTracks>, &SimulationCall<&Store::ReadBakeKeys>,
                &SimulationCall<&Store::ReleaseBake>};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_PHYSICS_BACKEND_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (minor != 0) return MMS_E_VERSION;
            const MmsPhysicsBackendApiV1 api{{sizeof(MmsPhysicsBackendApiV1), 1, 0}, &i,
                [](void* context, const MmsPhysicsSolverV1* solver, MmsHandle* result) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    if (result) *result = 0;
                    if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
                    return physics_solver::Register(&client, solver, result, client.displayName);
                }, [](void* context, MmsHandle solver, MmsPhysicsSolverInfoV1* info) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
                    return physics_solver::Query(&client, solver, info);
                }, [](void* context, MmsHandle solver) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
                    return physics_solver::Select(&client, solver);
                }, [](void* context, MmsHandle solver) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
                    return physics_solver::Unregister(&client, solver);
                }};
            return Table(major, 0, bytes, out, api);
        }
#endif
#if MMD_ENABLE_DX12
        if (id == MMS_DX12_EXPORT_HISTORY_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx12ExportHistoryApiV1 api{Header<MmsDx12ExportHistoryApiV1>(), &i,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12ExportHistoryV1* out) -> MmsResult {
                    if (!context || !frame || !out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
                    if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& call = host.dx12Callback;
                    const auto& session = host.dx12Video;
                    if (host.closing || client.stopping || call.client != &client || call.frame != frame ||
                        !call.video || session.owner != &client || session.generation != frame->deviceGeneration ||
                        !(session.mode & (MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE | MMS_DX12_VIDEO_EXPORT_STILL_ALPHA)) ||
                        !session.previewGeneration) return MMS_E_NOT_READY;
                    *out = {Header<MmsDx12ExportHistoryV1>(), session.previewGeneration};
                    return MMS_OK;
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX12_SAMPLER_SNAPSHOT_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx12SamplerSnapshotApiV1 api{Header<MmsDx12SamplerSnapshotApiV1>(), &i,
                [](void* context, uint32_t stage, uint32_t slot, MmsDx12SamplerDefaultsV1* out) -> MmsResult {
                    if (!context) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto valid = ValidateSamplerSlot(stage, slot, out);
                    if (valid != MMS_OK) return valid;
                    if (host.closing || client.stopping || !host.samplerSnapshot) return MMS_E_NOT_READY;
                    return CopySamplerSlot(*host.samplerSnapshot, stage, slot, out);
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX12_SAMPLER_DEFAULTS_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx12SamplerDefaultsApiV1 api{Header<MmsDx12SamplerDefaultsApiV1>(), &i,
                [](void* context, const MmsDx12ViewportFrameV1* frame, uint32_t stage, uint32_t slot,
                   MmsDx12SamplerDefaultsV1* out) -> MmsResult {
                    if (!context || !frame) return MMS_E_ARGUMENT;
                    const auto valid = ValidateSamplerSlot(stage, slot, out);
                    if (valid != MMS_OK) return valid;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (host.closing || client.stopping || callback.client != &client || callback.frame != frame ||
                        !callback.targets || !callback.targets->samplerDefaults) return MMS_E_NOT_READY;
                    return CopySamplerSlot(*callback.targets->samplerDefaults, stage, slot, out);
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX12_DEPTH_TRANSFER_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            const MmsDx12DepthTransferApiV1 api{Header<MmsDx12DepthTransferApiV1>(), &i,
                [](void* context, const MmsDx12ViewportFrameV1* frame, DXGI_FORMAT format,
                   DXGI_SAMPLE_DESC samples, MmsDx12DepthTransferV1* out) -> MmsResult {
                    if (!context || !frame || !out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
                    if (out->h.major != 1 || out->h.minor != 0) return MMS_E_VERSION;
                    if (format == DXGI_FORMAT_UNKNOWN || mms::dx12::GetDepthFormats(format).dsv != format ||
                        samples.Count < 2 || samples.Count > D3D12_MAX_MULTISAMPLE_SAMPLE_COUNT) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (host.closing || client.stopping || callback.client != &client || callback.frame != frame ||
                        !callback.targets || !callback.targets->readDepthTransfer) return MMS_E_NOT_READY;
                    MmsDx12DepthTransferV1 policy{Header<MmsDx12DepthTransferV1>()};
                    const auto result = Boundary([&] {
                        return callback.targets->readDepthTransfer(callback.targets->context, format, samples, &policy);
                    });
                    if (result == MMS_OK) *out = policy;
                    return result;
                }};
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_DX12_MATERIAL_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (major != 1 || minor != 0) return MMS_E_VERSION;
            const MmsDx12MaterialApiV1 api{{sizeof(MmsDx12MaterialApiV1), 1, 0}, &i,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user);
                },
                [](void* context) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping || host.storage.Prepared()) return MMS_E_NOT_READY;
                    if (host.selectingDx12Material) return MMS_E_BUSY;
                    return Boundary([&] {
                        return host.dx12MaterialRedraw && host.dx12MaterialRedraw() ? MMS_OK : MMS_E_NOT_READY;
                    });
                }};
            return Table(major, 0, bytes, out, api);
        }
        if (id == MMS_DX12_VIEWPORT_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (major != 1 || minor != 0) return MMS_E_VERSION;
            const MmsDx12ViewportApiV1 api{{sizeof(MmsDx12ViewportApiV1), 1, 0}, &i,
                [](void* context, MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    return host.SetViewportPass(client, host.dx12Pass, host.dx12Preview, record, retire, user);
                }, [](void* context) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping || host.storage.Prepared()) return MMS_E_NOT_READY;
                    return Boundary([&] {
                        return host.dx12ViewportProjectChanged && host.dx12ViewportProjectChanged(true)
                            ? MMS_OK : MMS_E_NOT_READY;
                    });
                }, [](void* context) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping || host.storage.Prepared()) return MMS_E_NOT_READY;
                    return Boundary([&] {
                        return host.dx12ViewportProjectChanged && host.dx12ViewportProjectChanged(false)
                            ? MMS_OK : MMS_E_NOT_READY;
                    });
                }, [](void* context, HWND window) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.dx12EditorOwner && host.dx12EditorOwner != &client) return MMS_E_BUSY;
                    if (window && (host.closing || client.stopping ||
                                   GetWindowThreadProcessId(window, nullptr) != host.thread)) return MMS_E_ARGUMENT;
                    host.dx12EditorWindow = window;
                    host.dx12EditorOwner = window ? &client : nullptr;
                    return MMS_OK;
                }, [](void* context, MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    return host.SetViewportPass(client, host.dx12Preview, host.dx12Pass, record, retire, user);
                }, [](void* context, MmsDx12ViewportCarrierV1 filter, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12CarrierFilter = filter;
                    client.dx12CarrierUser = filter ? user : nullptr;
                    return MMS_OK;
                }, [](void* context, uint32_t enabled) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (enabled > 1) return MMS_E_ARGUMENT;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12VideoModes = (client.dx12VideoModes & ~MMS_DX12_VIDEO_EXPORT_OPAQUE) |
                        (enabled ? MMS_DX12_VIDEO_EXPORT_OPAQUE : 0u);
                    return MMS_OK;
                }, [](void* context, MmsDx12ViewportRecordV1 record, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12Preprocess = record;
                    client.dx12PreprocessUser = record ? user : nullptr;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12EffectClocksV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame) return MMS_E_NOT_READY;
                    *out = *callback.clocks;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, const MmsDx12SceneTargetsV1* request) -> MmsResult {
                    if (!frame || !request) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets || !callback.targets->set)
                        return MMS_E_NOT_READY;
                    return callback.targets->set(callback.targets->context, *request);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.styles)
                        return MMS_E_NOT_READY;
                    *out = *callback.styles;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12SceneStateV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets)
                        return MMS_E_NOT_READY;
                    *out = callback.targets->initial;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12SceneTargetsV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.outputs)
                        return MMS_E_NOT_READY;
                    *out = *callback.outputs;
                    return MMS_OK;
                }, [](void* context, MmsDx12ViewportObjectCarriersV1 filter, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12ObjectCarriers = filter;
                    client.dx12ObjectCarriersUser = filter ? user : nullptr;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, const MmsDx12PostprocessImageV1* images,
                    uint32_t count) -> MmsResult {
                    if (!frame || (count && !images)) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->setPostprocessImages)
                        return MMS_E_NOT_READY;
                    return callback.targets->setPostprocessImages(callback.targets->context, *frame, images, count);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.postprocessImages)
                        return MMS_E_NOT_READY;
                    *out = *callback.postprocessImages;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12GeometryAssetCommandsV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readAssetCommands) return MMS_E_NOT_READY;
                    return callback.targets->readAssetCommands(callback.targets->context, out);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readAssignmentMaterialCounts) return MMS_E_NOT_READY;
                    return callback.targets->readAssignmentMaterialCounts(callback.targets->context, out);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12VideoSampleInfoV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame) return MMS_E_NOT_READY;
                    if (!callback.video) return MMS_E_NOT_FOUND;
                    *out = *callback.video;
                    return MMS_OK;
                }, [](void* context, MmsDx12ViewportRecordV1 callback, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12FramePrepare = callback;
                    client.dx12FramePrepareUser = callback ? user : nullptr;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readCarrierTextureModulations) return MMS_E_NOT_READY;
                    return callback.targets->readCarrierTextureModulations(callback.targets->context, out);
                }, [](void* context, uint32_t modes) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (modes & ~kDx12VideoExportModes) return MMS_E_ARGUMENT;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12VideoModes = modes;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, uint32_t* mode) -> MmsResult {
                    if (!frame || !mode) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame) return MMS_E_NOT_READY;
                    if (!callback.video) return MMS_E_NOT_FOUND;
                    *mode = host.dx12Video.mode;
                    return MMS_OK;
                }, [](void* context, MmsDx12VideoExportModesV1* out) -> MmsResult {
                    if (!out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    *out = {kDx12VideoExportModes, client.dx12VideoModes};
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readDrawMaterialCounts) return MMS_E_NOT_READY;
                    return callback.targets->readDrawMaterialCounts(callback.targets->context, out);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame) -> MmsResult {
                    if (!frame) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->requestMainStencil) return MMS_E_NOT_READY;
                    return callback.targets->requestMainStencil(callback.targets->context);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.materialShadows)
                        return MMS_E_NOT_READY;
                    *out = *callback.materialShadows;
                    return MMS_OK;
                }, [](void* context, const MmsDx12ViewportFrameV1* frame, DXGI_SAMPLE_DESC* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->sceneSamples.Count) return MMS_E_NOT_READY;
                    *out = callback.targets->sceneSamples;
                    return MMS_OK;
                }, [](void* context, int32_t order, MmsDx12ViewportRecordV1 record,
                      MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    return client.host->SetLayerProducer(client, order, record, retire, user);
                }, [](void* context, const MmsDx12ViewportFrameV1* frame,
                      const MmsDx12FrameLayerV1* layer) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    return client.host->PublishLayer(client, frame, layer);
                }};
            return Table(major, 0, bytes, out, api);
        }
#endif
        if (id == "mms.render") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, render.Api(i.render));
        }
        if (id == "mms.scene.evaluate" && evaluations) {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, evaluations->Api(i.evaluation));
        }
        if (id == "mms.scene" && scene) {
            if (!out || bytes < sizeof(MmsSceneApiV1)) return MMS_E_ARGUMENT;
            if (major != 1 || minor != 0) return MMS_E_VERSION;
            MmsSceneApiV1 api{};
            if (const auto result = scene->Api(i.scene, api)) return result;
            std::memcpy(out, &api, sizeof(api)); return MMS_OK;
        }
        if (id == MMS_SCENE_EDIT_SERVICE && (removeSceneAccessory || importSceneAccessory ||
                removeSceneModel || importSceneModel || setSceneAccessoryAttachment || setSceneAccessoryAttachments || i.trustedHostBridge)) {
            if (major != 1 || minor != 0) return MMS_E_VERSION;
            MmsSceneEditApiV1 api{Header<MmsSceneEditApiV1>(), &i, removeSceneAccessory ? [](void* context, MmsObjectRef object) {
                return Boundary([&] {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& instance = *static_cast<Instance*>(context);
                    auto& host = *instance.host;
                    return host.SceneEditCall(instance, [&] { return host.removeSceneAccessory(object); });
                });
            } : nullptr, importSceneAccessory ? ImportSceneObject<false> : nullptr,
               removeSceneModel ? [](void* context, MmsObjectRef object) {
                return Boundary([&] {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& instance = *static_cast<Instance*>(context);
                    auto& host = *instance.host;
                    return host.SceneEditCall(instance, [&] { return host.removeSceneModel(object); });
                });
            } : nullptr,
               importSceneModel ? ImportSceneObject<true> : nullptr,
               setSceneAccessoryAttachment ? [](void* context, const MmsAccessoryAttachmentEditV1* request) {
                return Boundary([&]() -> MmsResult {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& instance = *static_cast<Instance*>(context);
                    auto& host = *instance.host;
                    return host.SceneEditCall(instance, [&]() -> MmsResult {
                        if (!Valid(request)) return MMS_E_ARGUMENT;
                        const MmsAccessoryAttachmentEditV1 copied = *request;
                        return host.setSceneAccessoryAttachment(copied);
                    });
                });
            } : nullptr, setSceneAccessoryAttachments ? SetAccessoryAttachmentBatch : nullptr, ReadSceneEditSource};
            return Table(major, 0, bytes, out, api);
        }
        if (id == "mms.settings" && globalSettings && !i.settingsManifestId.empty()) {
            if (settingsTeardown || closing || i.stopping) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, SettingsApi(i));
        }
        if (id == "mms.storage") {
            return Table(major, minor, bytes, out, storage.Api(i.storage));
        }
        if (id == "mms.edit" && edits) {
            if (major != 1 || minor != 0) return MMS_E_VERSION;
            auto api = EditApi(i);
            if (evaluations && evaluations->SupportsMotionWrite()) {
                api.stageBoneMotionRange = [](void* context, MmsHandle transaction, MmsHandle source,
                    const MmsBoneMotionReplaceV1* request) {
                    return Boundary([&] {
                        if (!context) return MMS_E_ARGUMENT;
                        auto& instance = *static_cast<Instance*>(context);
                        return instance.host->StageNativeMotion(instance, transaction, source, request,
                            &EvaluationStore::StageMotion);
                    });
                };
            }
            if (evaluations && evaluations->SupportsMorphMotionWrite()) {
                api.stageMorphMotionRange = [](void* context, MmsHandle transaction, MmsHandle source,
                    const MmsMorphMotionReplaceV1* request) {
                    return Boundary([&] {
                        if (!context) return MMS_E_ARGUMENT;
                        auto& instance = *static_cast<Instance*>(context);
                        return instance.host->StageNativeMotion(instance, transaction, source, request,
                            &EvaluationStore::StageMorphMotion);
                    });
                };
            }
            if (evaluations && evaluations->SupportsMotionBatch()) {
                api.stageMotionBatch = [](void* context, MmsHandle transaction, const MmsMotionBatchV1* request) {
                    return Boundary([&]() -> MmsResult {
                        if (!context) return MMS_E_ARGUMENT;
                        auto& instance = *static_cast<Instance*>(context);
                        auto& host = *instance.host;
                        return host.EditCall(instance, [&](auto&) {
                            return host.edits->StageNative(instance.edit, transaction, [&](auto& change) {
                                return host.evaluations->StageCombinedMotion(instance.evaluation, request, change);
                            });
                        });
                    });
                };
            }
            if (evaluations && evaluations->SupportsBoneMotionBatch()) {
                api.stageBoneMotionBatch = &StageMotionBatch<false>;
                api.stageSignedBoneMotionBatch = &StageMotionBatch<true>;
            }
            return Table(major, 0, bytes, out, api);
        }
        return MMS_E_NOT_FOUND;
    }
    MmsHostV1 Host(Instance& i) {
        MmsHostV1 h{}; h.h = Header<MmsHostV1>(); h.context = &i;
        h.queryService = [](void* p, MmsString name, uint32_t ma, uint32_t mi, uint32_t n, void* out) {
            return Boundary([&] { auto& i = *static_cast<Instance*>(p); return i.host->Query(i, name, ma, mi, n, out); });
        };
        h.registerProvider = [](void* p, MmsString service, MmsString id, const void* table, uint32_t bytes, MmsHandle* out) -> MmsResult {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); if (GetCurrentThreadId() != i.host->thread) return MMS_E_THREAD;
                if (i.stopping) return MMS_E_NOT_READY;
                if (String(service) == "mms.serializer") {
                    if (i.host->edits && i.host->edits->InCallback()) return MMS_E_BUSY;
                    return i.host->storage.Register(i.storage,id,table,bytes,out);
                }
                return MMS_E_UNSUPPORTED;
            });
        };
        h.unregisterProvider = [](void* p, MmsHandle h) { return Boundary([&]() -> MmsResult {
            auto& i = *static_cast<Instance*>(p);
            if (GetCurrentThreadId() != i.host->thread) return MMS_E_THREAD;
            if (i.host->edits && i.host->edits->InCallback()) return MMS_E_BUSY;
            return i.host->storage.Unregister(i.storage,h);
        }); };
        h.log = [](void* p, uint32_t severity, MmsString s) {
            Boundary([&] { auto& i = *static_cast<Instance*>(p); if (severity > 3) return MMS_E_ARGUMENT;
                i.host->Write(i.ui.id + " [" + std::to_string(severity) + "] " + String(s)); return MMS_OK; });
        };
        h.enqueueUi = [](void* p, void(MMS_CALL *run)(void*), void(MMS_CALL *cancel)(void*), void* context, MmsHandle* out) {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host;
                if (!run || !cancel || !out) return MMS_E_ARGUMENT;
                std::lock_guard<std::mutex> lock(host.mutex);
                if (i.stopping.load()) return MMS_E_NOT_READY;
                if (host.tasks.size() >= 65536) return MMS_E_BUSY;
                auto h = host.nextTask++; auto t = std::make_shared<Task>(Task{&i, h, run, cancel, context});
                if (host.registry.Refresh().ReadOnlyCause(i.refresh)) t->refreshCause = &i.refresh;
                host.tasks.emplace(h, t);
                if (!PostMessageW(host.wake, kDrain, 0, 0)) { host.tasks.erase(h); return MMS_E_FAILED; }
                *out = h; return MMS_OK;
            });
        };
        h.cancelUi = [](void* p, MmsHandle handle) {
            return Boundary([&]() -> MmsResult {
                auto& i = *static_cast<Instance*>(p); auto& host = *i.host; std::lock_guard<std::mutex> lock(host.mutex);
                auto it = host.tasks.find(handle); if (it == host.tasks.end() || it->second->owner != &i) return MMS_E_NOT_FOUND;
                if (it->second->running) return MMS_E_BUSY;
                it->second->cancel = true; PostMessageW(host.wake, kDrain, 0, 0); return MMS_OK;
            });
        };
        return h;
    }
    void DrainRefresh() {
        if (GetCurrentThreadId() != thread || draining || closing || active || render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            (edits && edits->InCallback()) || (refreshGuard && !refreshGuard())) return;
        registry.Refresh().Drain();
    }
    void RetryTasks() noexcept {
        // A modal/read-only callback can consume every posted wake while the
        // mutation gate is closed. Retain a bounded, non-recursive retry until
        // callbacks and project preparation finish. Do not run plugin code here.
        bool failed = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (tasks.empty() && pendingPropertyChanges.Empty()) KillTimer(wake, kTaskRetry);
            else failed = !SetTimer(wake, kTaskRetry, 16, nullptr);
        }
        if (failed) Write("UI task retry timer unavailable; pending tasks retained");
    }
    void Drain() {
        if (GetCurrentThreadId() != thread || draining || active || render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            (edits && edits->InCallback())) return;
        draining = true;
        struct Guard { bool& b; ~Guard() { b = false; } } guard{draining};
        // Work scheduled by a callback remains queued for the next dispatch.
        // A fixed batch prevents a self-enqueueing plugin from starving input.
        std::vector<std::shared_ptr<Task>> batch;
        { std::lock_guard<std::mutex> lock(mutex); for (const auto& [id, t] : tasks) { if (batch.size() == 64) break; batch.push_back(t); } }
        for (const auto& t : batch) {
            bool cancel;
            { std::lock_guard<std::mutex> lock(mutex); t->running = true; cancel = t->cancel || t->owner->stopping; }
            ++active;
            runningEditTask = cancel ? nullptr : t->owner;
            const auto inherited = registry.Refresh().ExchangeInheritedReadOnlyCause(t->refreshCause);
            struct RefreshCauseGuard {
                UiRefreshQueue& queue; const RefreshClient* previous;
                ~RefreshCauseGuard() { queue.ExchangeInheritedReadOnlyCause(previous); }
            } refreshCause{registry.Refresh(), inherited};
            const auto call = [&] { return Boundary([&] { (cancel ? t->cancelled : t->run)(t->context); return MMS_OK; }); };
            auto r = t->refreshCause ? registry.WithReadOnlyCallback(call) : call();
            runningEditTask = nullptr;
            --active; if (r) { CancelFailedEdit(*t->owner); Write(t->owner->ui.id + ": queued callback threw an exception"); }
            { std::lock_guard<std::mutex> lock(mutex); tasks.erase(t->handle); }
        }
        {
            std::lock_guard<std::mutex> lock(mutex); if (!tasks.empty()) PostMessageW(wake, kDrain, 0, 0);
        }
        std::vector<std::shared_ptr<BudgetedTask>> uiBatch;
        {
            std::lock_guard<std::mutex> lock(budgetedMutex);
            for (const auto& [id, t] : budgetedTasks) {
                if (t->kind == MMS_TASK_UI && t->status == MMS_TASK_PENDING) {
                    uiBatch.push_back(t);
                    if (uiBatch.size() == 32) break;
                }
            }
        }
        for (const auto& t : uiBatch) {
            bool cancel = false;
            {
                std::lock_guard<std::mutex> lock(budgetedMutex);
                if (t->status != MMS_TASK_PENDING) continue;
                t->status = MMS_TASK_RUNNING;
                cancel = t->cancelRequested || (t->owner && t->owner->stopping.load());
            }
            ++active;
            MmsResult r = MMS_OK;
            if (cancel) {
                if (t->onCancel) Boundary([&] { t->onCancel(t->context); return MMS_OK; });
                r = MMS_E_CANCELLED;
            } else {
                r = Boundary([&] { return t->run(t->context); });
            }
            --active;
            {
                std::lock_guard<std::mutex> lock(budgetedMutex);
                t->result = r;
                t->status = cancel ? MMS_TASK_CANCELLED : (r == MMS_OK ? MMS_TASK_COMPLETED : MMS_TASK_FAILED);
            }
        }
        {
            std::lock_guard<std::mutex> lock(budgetedMutex);
            for (const auto& [id, t] : budgetedTasks) {
                if (t->kind == MMS_TASK_UI && t->status == MMS_TASK_PENDING) {
                    PostMessageW(wake, kDrain, 0, 0);
                    break;
                }
            }
        }
        // Registry and layout mutations are coalesced here, outside the
        // registry callback, so a plugin onEvent sees the final revision.
        if (uiRegistryChanged) {
            uiRegistryChanged = false;
            MmsRevisionEventV1 event{Header<MmsRevisionEventV1>(), registry.Revision()};
            Event(MMS_EVENT_UI_REGISTRY_CHANGED, {&event, sizeof(event)}, 1);
        }
        if (layoutChanged) {
            layoutChanged = false;
            MmsRevisionEventV1 event{Header<MmsRevisionEventV1>(), layoutRevision};
            Event(MMS_EVENT_LAYOUT_CHANGED, {&event, sizeof(event)}, 1);
        }
        FlushPropertyChanges();
    }
    void Event(uint32_t kind, MmsBytes payload = {}, uint32_t version = 0,
               MmsObjectRef object = {}) {
        if (GetCurrentThreadId() != thread || sending || active || render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            (edits && edits->InCallback())) return;
        sending = true; struct Guard { bool& v; ~Guard() { v = false; } } guard{sending};
        MmsEventV1 event{}; event.h = Header<MmsEventV1>(); event.kind = kind; event.sequence = sequence++;
        event.payload = payload; event.payloadVersion = version; event.object = object;
        for (const auto& i : instances) if (i->started && !i->stopping) {
            ++active; auto r = Boundary([&] { i->api.onEvent(i->instance, &event); return MMS_OK; }); --active;
            if (r) try { Write(i->ui.id + ": event callback failed"); } catch (...) {}
        }
        if (kind < 64) {
            const uint64_t bit = 1ull << kind;
            std::vector<std::shared_ptr<EventSub>> matched;
            for (const auto& [h, s] : eventSubs) {
                if (s->active && s->owner && s->owner->started && !s->owner->stopping.load() && (s->eventMask & bit)) {
                    matched.push_back(s);
                }
            }
            for (const auto& s : matched) {
                if (!s->active || !s->owner || s->owner->stopping.load()) continue;
                ++active;
                auto r = Boundary([&] { s->onEvent(s->context, &event); return MMS_OK; });
                --active;
                ++s->delivered;
                s->lastSequence = event.sequence;
                if (r) try { Write(s->owner->ui.id + ": event subscription callback failed"); } catch (...) {}
            }
        }
    }
    void RecordDeviceLost(uint64_t generation) noexcept {
        if (!generation) return;
        // A repeated report of the same loss must not create a second epoch.
        if (deviceLost && latestLossGeneration == generation) return;
        deviceLost = true;
        latestLossGeneration = generation;
        currentGeneration = generation;
        ++lossEpoch;
        ++deviceEventRevision;
        deviceEventsPending = true;
    }
    void RecordDeviceRestored(uint64_t generation) noexcept {
        // A restore without a recorded loss, or with generation zero, is not a
        // valid device sequence and creates no notification.
        if (!generation || !deviceLost) return;
        deviceLost = false;
        currentGeneration = generation;
        ++deviceEventRevision;
        deviceEventsPending = true;
    }
    bool DeviceEventsPending() const noexcept { return deviceEventsPending; }
    bool FlushDeviceEvents() noexcept {
        if (!deviceEventsPending) return true;
        // Same safe dispatch boundary as Event, plus Render must have no pending
        // lease drain: a plugin may only reacquire resources after the loss was
        // released outside a callback.
        if (GetCurrentThreadId() != thread || sending || active || render.InCallback() || registry.InCallback() ||
            storage.InCallback() || storage.Prepared() || (edits && edits->InCallback()) ||
            render.DeviceLossPending()) return false;
        sending = true;
        struct Guard { bool& value; ~Guard() { value = false; } } guard{sending};
        // Snapshot scalars only; the instance list is walked in place so a batch
        // never allocates. A RecordDevice* call from inside a callback bumps the
        // revision, abandoning the rest of this batch instead of delivering an
        // older RESTORED after a newer LOST.
        const uint64_t revision = deviceEventRevision;
        const uint64_t epoch = lossEpoch, lossGeneration = latestLossGeneration;
        const uint64_t generation = currentGeneration;
        const bool available = !deviceLost;
        for (const auto& instance : instances) {
            auto& i = *instance;
            if (!i.started || i.stopping || i.deviceLossEpoch == epoch) continue;
            if (deviceEventRevision != revision) return false;
            MmsDeviceEventV1 payload{Header<MmsDeviceEventV1>(), lossGeneration, 0, 0};
            MmsEventV1 event{};
            event.h = Header<MmsEventV1>();
            event.kind = MMS_EVENT_DEVICE_LOST;
            event.payloadVersion = 1;
            event.sequence = sequence++;
            event.payload = {&payload, sizeof(payload)};
            // Commit first: an exception still counts as attempted, and a later
            // flush must not repeat this epoch for the same plugin.
            i.deviceLossEpoch = epoch;
            ++active;
            const auto result = Boundary([&] { i.api.onEvent(i.instance, &event); return MMS_OK; });
            --active;
            // A log allocation failure must not interrupt delivery to the rest.
            if (result) try { Write(i.ui.id + ": device lost event callback failed"); } catch (...) {}
        }
        if (deviceEventRevision != revision) return false;
        if (!available) { deviceEventsPending = false; return true; }
        // Every instance was offered the loss above; only now deliver the restore
        // to the ones that have not seen this generation yet.
        for (const auto& instance : instances) {
            auto& i = *instance;
            if (!i.started || i.stopping || i.deviceRestoredGeneration == generation) continue;
            if (deviceEventRevision != revision) return false;
            MmsDeviceEventV1 payload{Header<MmsDeviceEventV1>(), generation, 0, 0};
            MmsEventV1 event{};
            event.h = Header<MmsEventV1>();
            event.kind = MMS_EVENT_DEVICE_RESTORED;
            event.payloadVersion = 1;
            event.sequence = sequence++;
            event.payload = {&payload, sizeof(payload)};
            i.deviceRestoredGeneration = generation;
            ++active;
            const auto result = Boundary([&] { i.api.onEvent(i.instance, &event); return MMS_OK; });
            --active;
            if (result) try { Write(i.ui.id + ": device restored event callback failed"); } catch (...) {}
        }
        if (deviceEventRevision != revision) return false;
        deviceEventsPending = false;
        return true;
    }
    void BroadcastPropertyChanged(const std::string& id, uint64_t revision) {
        if (id.empty() || !revision) return;
        MmsPropertyEventV1 payload{Header<MmsPropertyEventV1>(), {id.data(), id.size()}, {}, revision};
        Event(MMS_EVENT_PROPERTY_CHANGED, {&payload, sizeof(payload)}, 1);
    }
    // A declarative property edit commits inside a plugin callback, where Event
    // dispatch is illegal. Keep the change until Drain can broadcast it outside
    // the callback.
    void WakePropertyChanges() noexcept {
        if (pendingPropertyChanges.Empty()) return;
        if (!PostMessageW(wake, kDrain, 0, 0) && !SetTimer(wake, kTaskRetry, 16, nullptr))
            try { Write("property notification wake unavailable; pending changes retained"); } catch (...) {}
    }
    void FlushPropertyChanges() {
        if (pendingPropertyChanges.Empty() || GetCurrentThreadId() != thread || sending || active ||
            render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            (edits && edits->InCallback())) return;
        while (!pendingPropertyChanges.Empty()) {
            const auto& item = pendingPropertyChanges.Front();
            if (Boundary([&] { BroadcastPropertyChanged(item.first, item.second); return MMS_OK; }) != MMS_OK) {
                WakePropertyChanges(); return;
            }
            pendingPropertyChanges.Pop();
        }
    }
    bool StopOne(Instance& i) {
        if (!physics_solver::RevokeOwner(&i)) return false;
        i.stopping = true; i.ui.stopping = true; i.scene.stopping = true; i.storage.stopping = true; i.edit.stopping = true; i.status.stage = "stopping";
#if !MMD_ORIGINAL_PROFILE
        simulation.DropOwner(&i);
#endif
        registry.RevokeLayoutPreviews(i.ui);
        // Retire even clients with no callbacks in the dispatch list. Cached
        // service tables must not resurrect callbacks from stop/destroy.
        i.render.retired = true;
        render.DropClient(i.render.id);
        Dx12ReadbackHost::Get().Retire(i.readback);
        if (dx12Pass == &i) dx12Pass = nullptr;
        if (dx12Preview == &i) dx12Preview = nullptr;
        RetireDx12LayerProducer(i);
        i.dx12LayerProducer = nullptr;
        i.dx12LayerProducerRetire = nullptr;
        i.dx12LayerProducerUser = nullptr;
        RetireDx12Postprocess(i);
        if (dx12EditorOwner == &i) {
            dx12EditorOwner = nullptr;
            dx12EditorWindow = nullptr;
        }
        images.Retire(i.images);
        if (evaluations) evaluations->Retire(i.evaluation);
        registry.Refresh().Retire(i.refresh);
        if (edits && !edits->Retire(i.edit)) return false;
        if (i.stopFailed) return false;
        { std::lock_guard<std::mutex> lock(mutex); for (auto& [id, task] : tasks) if (task->owner == &i) task->cancel = true; }
        for (auto it = eventSubs.begin(); it != eventSubs.end();) {
            if (it->second->owner == &i) { it->second->active = false; it = eventSubs.erase(it); }
            else ++it;
        }
        for (auto it = canvasLeases.begin(); it != canvasLeases.end();) {
            if (it->second.owner == &i) it = canvasLeases.erase(it);
            else ++it;
        }
        for (auto it = uiCanvases.begin(); it != uiCanvases.end();) {
            if (it->second->owner == &i) it = uiCanvases.erase(it);
            else ++it;
        }
        for (auto it = topologyLeases.begin(); it != topologyLeases.end();) {
            if (it->second->owner == &i) it = topologyLeases.erase(it);
            else ++it;
        }
        for (auto it = topologyMaps.begin(); it != topologyMaps.end();) {
            if (it->second->owner == &i) it = topologyMaps.erase(it);
            else ++it;
        }
        for (auto it = dataBlockLeases.begin(); it != dataBlockLeases.end();) {
            if (it->second->owner == &i) it = dataBlockLeases.erase(it);
            else ++it;
        }
        for (auto it = dataSchemas.begin(); it != dataSchemas.end();) {
            if (it->second.owner == &i) it = dataSchemas.erase(it);
            else ++it;
        }
        for (auto it = formatLeases.begin(); it != formatLeases.end();) {
            if (it->second->owner == &i) it = formatLeases.erase(it);
            else ++it;
        }
        for (auto it = formatProviders.begin(); it != formatProviders.end();) {
            if (it->second.owner == &i) it = formatProviders.erase(it);
            else ++it;
        }
        for (auto it = computeDeformers.begin(); it != computeDeformers.end();) {
            if (it->second.owner == &i) it = computeDeformers.erase(it);
            else ++it;
        }
        for (auto it = animLayerLeases.begin(); it != animLayerLeases.end();) {
            if (it->second->owner == &i) it = animLayerLeases.erase(it);
            else ++it;
        }
        for (auto it = animLayers.begin(); it != animLayers.end();) {
            if (it->second.owner == &i) it = animLayers.erase(it);
            else ++it;
        }
        for (auto it = paramTracks.begin(); it != paramTracks.end();) {
            if (it->second.owner == &i) it = paramTracks.erase(it);
            else ++it;
        }
        {
            std::lock_guard<std::mutex> lock(budgetedMutex);
            for (auto& [id, task] : budgetedTasks) {
                if (task->owner == &i && task->status == MMS_TASK_PENDING) task->cancelRequested = true;
            }
        }
        budgetedCv.notify_all();
        Drain();
        {
            std::unique_lock<std::mutex> lock(budgetedMutex);
            budgetedCv.wait_for(lock, std::chrono::seconds(2), [&] {
                for (const auto& [id, task] : budgetedTasks) {
                    if (task->owner == &i && (task->status == MMS_TASK_PENDING || task->status == MMS_TASK_RUNNING)) return false;
                }
                return true;
            });
            for (const auto& [id, task] : budgetedTasks) {
                if (task->owner == &i && (task->status == MMS_TASK_PENDING || task->status == MMS_TASK_RUNNING)) return false;
            }
        }
        std::vector<std::shared_ptr<BudgetedTask>> retiredTasks;
        {
            std::lock_guard<std::mutex> lock(budgetedMutex);
            for (auto it = budgetedTasks.begin(); it != budgetedTasks.end();) {
                if (it->second->owner == &i) {
                    retiredTasks.push_back(std::move(it->second));
                    it = budgetedTasks.erase(it);
                } else ++it;
            }
        }
        for (const auto& task : retiredTasks) {
            if (task->destroy && !task->destroyed) {
                task->destroyed = true;
                Boundary([&] { task->destroy(task->context); return MMS_OK; });
            }
        }
        MmsResult r = MMS_OK;
        if (i.instance && !i.stopSucceeded) {
            ++active; r = Boundary([&] { return i.api.stop(i.instance); }); --active;
            if (r == MMS_OK) i.stopSucceeded = true;
        }
        if (r != MMS_OK) {
            if (r != MMS_E_BUSY) { i.stopFailed = true; i.status.error = "stop returned " + std::to_string(r); Write(i.ui.id + ": " + i.status.error); }
            return false;
        }
        { std::lock_guard<std::mutex> lock(mutex); for (const auto& [id, task] : tasks) if (task->owner == &i) return false; }
        if (images.HasLeases(i.images) || registry.HasLeases(i.ui) || registry.Refresh().HasLeases(i.refresh) || (scene && scene->HasLeases(i.scene))) return false;
        if (evaluations && evaluations->HasLeases(i.evaluation)) return false;
        if (!storage.Retire(i.storage)) return false;
        r = Boundary([&] { registry.Retire(i.ui); return MMS_OK; });
        if (r != MMS_OK || registry.HasLeases(i.ui)) {
            i.stopFailed = true; i.status.error = "UI retirement failed; code retained"; Write(i.ui.id + ": " + i.status.error); return false;
        }
        if (i.instance) { ++active; r = Boundary([&] { i.api.destroy(i.instance); return MMS_OK; }); --active; }
        if (r != MMS_OK) { i.stopFailed = true; i.status.error = "destroy failed; code retained"; return false; }
        i.instance = nullptr; i.started = false; i.status.stage = "stopped";
        // Destroy dependents before releasing any dependency library.
        while (!i.code.modules.empty()) i.code.modules.pop_back(); i.code.entry = nullptr; return true;
    }
    bool Stop() {
        if (GetCurrentThreadId() != thread || dx12Video.generation || active || render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            (edits && edits->InCallback())) return false;
        if (!closing) {
            // Deliver committed property edits to every live subscriber before
            // UI_CLOSING and before any instance enters stopping. If dispatch
            // cannot complete, retain the manager and retry at a safe point.
            FlushPropertyChanges();
            if (!pendingPropertyChanges.Empty()) { WakePropertyChanges(); return false; }
            settingsTeardown = true;
            sceneEditSources->Retire();
            Event(MMS_EVENT_UI_CLOSING); SavePreferences(); closing = true;
        }
        KillTimer(wake, kRefreshRetry);
        for (const auto& i : instances) {
            i->stopping = true; i->ui.stopping = true; i->scene.stopping = true;
#if !MMD_ORIGINAL_PROFILE
            simulation.DropOwner(i.get());
#endif
            registry.RevokeLayoutPreviews(i->ui);
            images.Retire(i->images);
            if (evaluations) evaluations->Retire(i->evaluation);
            registry.Refresh().Retire(i->refresh);
        }
        bool complete = true; std::set<std::string> keep;
        for (auto it = instances.rbegin(); it != instances.rend(); ++it) {
            auto& i = **it;
            if (keep.count(i.ui.id) || !StopOne(i)) { complete = false; for (const auto& d : i.dependencies) keep.insert(d); }
        }
        return complete;
    }
    void ConfigureInstance(Instance& i, const std::string& id, const fs::path& package) {
        i.host = this; i.ui = {&registry, id}; i.render.id = id;
        i.status = {id, "validated", {}, package};
        if (Dx12ReadbackHost::Get().Open(i.readback) != MMS_OK)
            throw std::runtime_error("readback owner allocation failed");
        i.images.owner = &images;
        i.scene.textureImages = images.SceneTextureApi(i.images);
        i.evaluation.owner = evaluations.get();
#if !MMD_ORIGINAL_PROFILE
        if (captureSimulation) {
            i.evaluation.simulation = &simulation;
            i.evaluation.simulationOwner = &i;
        }
#endif
        i.storage.store = &storage; i.storage.id = id;
        i.edit.store = edits.get(); i.edit.id = id;
        i.refresh.queue = &registry.Refresh(); i.refresh.owner = id;
    }
    MmsResult AttachInternalPlugin(HMODULE module, const std::string& id) noexcept {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (closing || settingsTeardown) return MMS_E_NOT_READY;
        if (active || sending || draining || dx9ValidationActive || dx12Video.generation ||
            render.InCallback() || registry.InCallback() || storage.InCallback() || storage.Prepared() ||
            notifyingEdit || editCallOwner || forwardingEdit || selectingDx12Material ||
            dispatchingDx12Postprocess || dx12Callback.client || physics_solver::Busy() ||
            (edits && (edits->InCallback() || edits->HasPending()))) return MMS_E_BUSY;
        if (!module || !ValidId(id)) return MMS_E_ARGUMENT;
        for (const auto& existing : instances) if (existing->ui.id == id) {
            const auto source = existing->internalModule ? existing->internalModule : existing->code.entry;
            if (source != module) return MMS_E_CONFLICT;
            return existing->started && !existing->stopping ? MMS_OK : MMS_E_NOT_READY;
        }
        for (const auto& existing : failed) if (existing.id == id) return MMS_E_CONFLICT;
        return Boundary([&]() -> MmsResult {
            auto retained = std::make_shared<LoadedModule>();
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(module), &retained->handle)) return MMS_E_NOT_FOUND;
            if (retained->handle != module) return MMS_E_ARGUMENT;
            std::wstring filename(32768, 0);
            const auto length = GetModuleFileNameW(module, filename.data(), static_cast<DWORD>(filename.size()));
            if (!length || length >= filename.size()) return MMS_E_FAILED;
            filename.resize(length); retained->path = filename;
            const auto get = reinterpret_cast<MmsPluginGetApiFn>(GetProcAddress(module, "MMSPluginGetApi"));
            if (!get) return MMS_E_NOT_FOUND;
            HMODULE factoryModule = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(get), &factoryModule) || factoryModule != module) return MMS_E_ARGUMENT;
            auto instance = std::make_unique<Instance>();
            auto& i = *instance;
            ConfigureInstance(i, id, retained->path.parent_path());
            i.trustedHostBridge = true;
            i.internalModule = module;
            i.code.entry = module;
            i.code.modules.push_back(std::move(retained));
            // Publish ownership before the first foreign callback. Failed create
            // calls may still leave tasks, leases or an invalid non-null instance.
            instances.push_back(std::move(instance));
            const auto result = Boundary([&]() -> MmsResult {
                i.displayName = Wide(id);
                const auto paired = registry.Refresh().PropertyRefresh().BindClient(i.refresh, i.ui);
                if (paired != MMS_OK) return paired;
                i.status.stage = "loaded";
                auto r = StartCallback(i, [&] { return get(1, 0, sizeof(i.api), &i.api); });
                if (r != MMS_OK) return r;
                if (i.api.h.size != sizeof(i.api) || i.api.h.major != 1 || i.api.h.minor != 0)
                    return MMS_E_VERSION;
                if (!i.api.create || !i.api.start || !i.api.onEvent || !i.api.stop || !i.api.destroy)
                    return MMS_E_ARGUMENT;
                const auto user = userRoot / Wide(id);
                fs::create_directories(user);
                const auto package = Utf8(i.status.package.native());
                const auto userPath = Utf8(fs::absolute(user).native());
                const MmsCreateInfoV1 info{Header<MmsCreateInfoV1>(), Text(id), Text(package), Text(userPath), MMS_COMPUTE_CPU, 0};
                i.table = Host(i);
                r = StartCallback(i, [&] { return i.api.create(&i.table, &info, &i.instance); });
                if (r != MMS_OK || !i.instance) {
                    // Match ordinary loading: an unpublished non-null result
                    // cannot safely be passed to stop/destroy after failed create.
                    if (i.instance) { i.stopFailed = true; i.stopping = true; i.ui.stopping = true; }
                    return r != MMS_OK ? r : MMS_E_FAILED;
                }
                i.status.stage = "created";
                r = StartCallback(i, [&] { return i.api.start(i.instance); });
                if (r != MMS_OK) return r;
                i.started = true; i.status.stage = "started";
                StartCallback(i, [&] { Write(id + ": internal plugin started"); return MMS_OK; });
                return MMS_OK;
            });
            if (result != MMS_OK) {
                const auto stopped = Boundary([&] { return StopOne(i) ? MMS_OK : MMS_E_BUSY; });
                i.status.stage = stopped == MMS_OK ? "failed" : "stopping";
                i.status.error = "internal plugin attach failed result=" + std::to_string(result);
                Write(id + ": " + i.status.error);
                return result;
            }
            // Existing plugins already received UI_READY from Load. Notify only
            // the newly attached client, using the usual event failure policy.
            MmsEventV1 event{}; event.h = Header<MmsEventV1>();
            event.kind = MMS_EVENT_UI_READY; event.sequence = sequence++;
            ++active;
            const auto notified = Boundary([&] { i.api.onEvent(i.instance, &event); return MMS_OK; });
            --active;
            if (notified != MMS_OK) try { Write(id + ": event callback failed"); } catch (...) {}
            PostMessageW(wake, kDrain, 0, 0);
            return MMS_OK;
        });
    }
    void Load(const fs::path& root) {
        if (GetCurrentThreadId() != thread || closing || !instances.empty()) throw std::runtime_error("plugin manager already started or wrong thread");
        loadAttempted = true;
        auto discovered = Discover(root); for (const auto& d : discovered.diagnostics) Write(d);
        auto order = Resolve(discovered, [&](const std::string& d) { Write(d); }); std::set<std::string> started;
        for (size_t index : order) {
            const auto& m = discovered.packages[index];
            if (m.kind == Manifest::Kind::LegacyMmdPlugin) continue;
            if (m.kind == Manifest::Kind::LegacyMme) {
                const auto& legacy = LegacyMmeStatus();
                const bool loaded = legacy.loaded && legacy.id == m.id;
                failed.push_back({m.id, loaded ? "legacy-loaded" : "failed",
                    loaded ? std::string{} : (legacy.error.empty() ? "legacy MME requires graphics startup and restart" : legacy.error), m.package});
                // Legacy packages do not supply native ABI services or a
                // hot-unload lifecycle. They cannot satisfy native dependencies.
                continue;
            }
            auto instance = std::make_unique<Instance>(); auto& i = *instance;
            ConfigureInstance(i, m.id, m.package);
            if (globalSettings && std::find(m.capabilities.begin(), m.capabilities.end(), "settings.global") != m.capabilities.end())
                i.settingsManifestId = m.id;
            for (const auto& dep : m.dependencies) i.dependencies.push_back(dep.id);
            bool ready = std::all_of(i.dependencies.begin(), i.dependencies.end(), [&](const auto& d) { return started.count(d) != 0; });
            if (!ready) { i.status.stage = "failed"; i.status.error = "dependency failed to start"; failed.push_back(i.status); Write(m.id + ": " + i.status.error); continue; }
            try {
                i.displayName = Wide(m.name.empty() ? m.id : m.name);
                const auto paired = registry.Refresh().PropertyRefresh().BindClient(i.refresh, i.ui);
                if (paired != MMS_OK) throw std::runtime_error("property refresh client pairing failed result=" + std::to_string(paired));
                for (const auto& required : m.services) {
                    // The service preflight must fit every published table,
                    // including append-only evaluation 1.5 (288 bytes).
                    alignas(8) unsigned char table[4096]{};
                    auto r = Query(i, Text(required.id), required.major, required.minor, sizeof(table), table);
                    if (r) throw std::runtime_error("required service unavailable: " + required.id + " result=" + std::to_string(r));
                }
                i.code = loader.Load(m, [&](const std::string& d) { Write(d); }); i.status.stage = "loaded";
                auto get = reinterpret_cast<MmsPluginGetApiFn>(GetProcAddress(i.code.entry, "MMSPluginGetApi"));
                if (!get) throw std::runtime_error("missing MMSPluginGetApi");
                auto r = Boundary([&] { return get(m.major, m.minor, sizeof(i.api), &i.api); });
                if (r || !Valid(&i.api) || !i.api.create || !i.api.start || !i.api.onEvent || !i.api.stop || !i.api.destroy) throw std::runtime_error("invalid plugin API result=" + std::to_string(r));
                auto user = userRoot / Wide(m.id); fs::create_directories(user);
                std::string package = Utf8(m.package.native()), userPath = Utf8(fs::absolute(user).native());
                MmsCreateInfoV1 info{Header<MmsCreateInfoV1>(), Text(m.id), Text(package), Text(userPath), MMS_COMPUTE_CPU, 0};
                i.table = Host(i);
                r = StartCallback(i, [&] { return i.api.create(&i.table, &info, &i.instance); });
                if (r || !i.instance) {
                    // A failing create must release its own unpublished instance.
                    // If it violates the contract, retain code/context rather than
                    // calling a destroy function with an unvalidated instance.
                    if (i.instance) { i.stopFailed = true; i.stopping = true; i.ui.stopping = true; }
                    throw std::runtime_error("create failed result=" + std::to_string(r));
                }
                i.status.stage = "created";
                r = StartCallback(i, [&] { return i.api.start(i.instance); });
                if (r) throw std::runtime_error("start failed result=" + std::to_string(r));
                i.started = true; i.status.stage = "started"; started.insert(m.id); Write(m.id + ": started");
                instances.push_back(std::move(instance));
            } catch (const std::exception& e) {
                i.status.stage = "failed"; i.status.error = e.what(); Write(m.id + " " + Utf8(m.package.native()) + ": " + i.status.error);
                auto error = i.status.error;
                // create can accept host tasks before failing with a null
                // instance. Its host context still owns those callbacks.
                // Cancellation must finish while both context and DLL live.
                bool stopped = StopOne(i); i.status.error = error; i.status.stage = stopped ? "failed" : "stopping";
                instances.push_back(std::move(instance));
            }
        }
        const auto preferencesResult = preferences.Load(registry);
        if (preferencesResult) Write("UI preferences load refused; original file preserved result=" + std::to_string(preferencesResult));
        Event(MMS_EVENT_UI_READY);
        PostMessageW(wake, kDrain, 0, 0);
    }
};
Manager::Manager(fs::path user, Log log, std::function<void()> changed, bool fallback, std::shared_ptr<SceneStore> scene, bool unifiedSettings,
    std::shared_ptr<EvaluationStore> evaluations, fs::path globalSettingsPath):
    impl_(std::make_unique<Impl>(std::move(user), std::move(log), std::move(changed), fallback,
        std::move(scene), unifiedSettings, std::move(evaluations), std::move(globalSettingsPath))) {}
Manager::~Manager() {
    if (!impl_) return;
    impl_->sceneEditSources->Retire();
    const auto stopped = Boundary([&] { return impl_->Stop() ? MMS_OK : MMS_E_BUSY; });
    const auto detached = Boundary([&] { return impl_->DetachEditHost(); });
    if (stopped != MMS_OK || detached != MMS_OK) {
        for (const auto& i : impl_->instances) i->code.Pin();
        impl_->Write("plugin stop is pending; retaining manager, instances and DLLs until process exit");
        // A busy worker may still use its host context. Keep that context and
        // its dispatch window alive, not just the DLL's code pages.
        impl_.release();
    }
}
void Manager::Load(const fs::path& root) { impl_->Load(root); }
MmsResult Manager::AttachInternalPlugin(HMODULE module, const std::string& id) noexcept {
    return impl_->AttachInternalPlugin(module, id);
}
void Manager::SetRefreshGuard(std::function<bool()> guard) {
    if (GetCurrentThreadId() != impl_->thread || ExecutingCallback()) throw std::invalid_argument("refresh configuration boundary");
    impl_->refreshGuard = std::move(guard);
}
#if !MMD_ORIGINAL_PROFILE
void Manager::SetPhysicsProjectCapture(physics_simulation::Capture capture) {
    impl_->captureSimulation = std::move(capture);
}
#endif
void Manager::AdvanceRefreshEpoch() {
    if (GetCurrentThreadId() != impl_->thread) throw std::invalid_argument("refresh epoch thread");
    impl_->dx12Video.previewGeneration = 0;
    impl_->registry.Refresh().AdvanceProjectEpoch();
}
void Manager::NotifyHistoryPublication(uint64_t revision) noexcept {
    auto& properties = impl_->registry.Refresh().PropertyRefresh();
    properties.NotifyHistory(revision);
    properties.HistoryWakeResult(PostMessageW(impl_->wake, Impl::kRefreshDrain, 0, 0) != FALSE);
}
void Manager::RecordDeviceLost(uint64_t generation) noexcept { impl_->RecordDeviceLost(generation); }
void Manager::RecordDeviceRestored(uint64_t generation) noexcept { impl_->RecordDeviceRestored(generation); }
bool Manager::DeviceEventsPending() const noexcept { return impl_->DeviceEventsPending(); }
bool Manager::FlushDeviceEvents() noexcept { return impl_->FlushDeviceEvents(); }
MmsResult Manager::AttachEditHost(EditHost& host) noexcept { return Boundary([&] { return impl_->AttachEditHost(host); }); }
MmsResult Manager::DetachEditHost() noexcept { return Boundary([&] { return impl_->DetachEditHost(); }); }
void Manager::SetEditPublished(std::function<void()> callback) {
    if (GetCurrentThreadId() != impl_->thread || ExecutingCallback()) throw std::invalid_argument("edit observer configuration boundary");
    impl_->editPublished = std::move(callback);
}
void Manager::SetSceneObjectEdit(std::function<MmsResult(MmsObjectRef)> removeAccessory,
                                 std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importAccessory,
                                 std::function<MmsResult(MmsObjectRef)> removeModel,
                                 std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importModel,
                                 std::function<MmsResult(const MmsAccessoryAttachmentEditV1&)> setAccessoryAttachment,
                                 std::function<MmsResult(const MmsAccessoryAttachmentBatchEditV1&,
                                     const std::shared_ptr<SceneEditSourceProof>&)> setAccessoryAttachments) {
    if (GetCurrentThreadId() != impl_->thread || impl_->loadAttempted || ExecutingCallback())
        throw std::invalid_argument("scene editor configuration boundary");
    impl_->removeSceneAccessory = std::move(removeAccessory);
    impl_->importSceneAccessory = std::move(importAccessory);
    impl_->removeSceneModel = std::move(removeModel);
    impl_->importSceneModel = std::move(importModel);
    impl_->setSceneAccessoryAttachment = std::move(setAccessoryAttachment);
    impl_->setSceneAccessoryAttachments = std::move(setAccessoryAttachments);
}
std::unique_ptr<ScopedHostSceneEditSource> Manager::EnterHostSceneEditSource(std::shared_ptr<SceneEditSourceProof> proof) {
    return impl_->EnterHostSceneEditSource(std::move(proof));
}
bool Manager::CanInvokeEdit() const noexcept { return impl_->CanInvokeEdit(); }
void Manager::Drain() { impl_->Drain(); }
bool Manager::FlushPropertyNotifications() noexcept {
    if (GetCurrentThreadId() != impl_->thread) return false;
    const auto result = Boundary([&] { impl_->FlushPropertyChanges(); return MMS_OK; });
    return result == MMS_OK && impl_->pendingPropertyChanges.Empty();
}
bool Manager::Stop() { return Boundary([&] { return impl_->Stop() ? MMS_OK : MMS_E_BUSY; }) == MMS_OK; }
void Manager::Event(uint32_t kind, MmsBytes payload, uint32_t version, MmsObjectRef object) {
    impl_->Event(kind,payload,version,object);
}
uint64_t Manager::ProjectEffectsProvider() const noexcept {
    const auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return 0;
    for (const auto& client : host.instances)
        if (client->started && !client->stopping && client->projectEffectsId) return client->projectEffectsId;
    return 0;
}
MmsResult Manager::InvokeProjectEffects(uint64_t provider,
    const std::function<MmsResult(const MmsProjectEffectsProviderV1&)>& invoke) noexcept {
    if (!provider || ProjectEffectsProvider() != provider) return MMS_E_NOT_READY;
    auto& host = *impl_;
    for (const auto& client : host.instances) {
        if (client->projectEffectsId != provider) continue;
        ++host.active;
        const auto result = Boundary([&] { return invoke(client->projectEffects); });
        --host.active;
        return result;
    }
    return MMS_E_NOT_READY;
}
UiRegistry& Manager::Ui() { return impl_->registry; }
RenderService& Manager::Render() { return impl_->render; }
bool Manager::HasDx12ViewportPass() const noexcept {
    const auto& host = *impl_;
    const auto* pass = host.ActiveViewportPass();
    return GetCurrentThreadId() == host.thread && !host.closing && pass &&
        pass->started && !pass->stopping && !InCallback();
}
bool Manager::HasDx12VideoExportPass(uint32_t mode) const noexcept {
    return HasDx12ViewportPass() && (impl_->ActiveViewportPass()->dx12VideoModes & mode) != 0;
}
MmsResult Manager::BeginDx12VideoExport(uint64_t generation, uint32_t mode, uint64_t previewGeneration) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
    if (!generation || !mode || (mode & (mode - 1)) || (mode & ~kDx12VideoExportModes)) return MMS_E_ARGUMENT;
    if (host.dx12Video.generation || InCallback()) return MMS_E_BUSY;
    if (host.closing) return MMS_E_NOT_READY;
    return Boundary([&] {
        Impl::VideoExport next;
        next.owner = HasDx12VideoExportPass(mode) ? host.ActiveViewportPass() : nullptr;
        host.CollectPostprocess(mode, next.postprocess);
        if (!next.owner && next.postprocess.empty()) return MMS_E_NOT_READY;
        next.generation = generation;
        next.previewGeneration = previewGeneration;
        next.mode = mode;
        host.dx12Video = std::move(next);
        return MMS_OK;
    });
}
void Manager::EndDx12VideoExport(uint64_t generation) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || ExecutingCallback()) return;
    auto& video = host.dx12Video;
    if (!generation || video.generation != generation) return;
    if (video.owner && video.called) {
        ++host.active;
        Boundary([&] { video.owner->dx12Retire(video.owner->dx12User, generation); return MMS_OK; });
        --host.active;
    }
    video = {};
}
void Manager::ReadDx12Carriers(const wchar_t* project, const MmsDx12SceneObjectV1* objects,
                              uint32_t count, uint8_t* consumed) noexcept {
    if (!HasDx12ViewportPass()) return;
    auto& host = *impl_;
    auto& client = *host.ActiveViewportPass();
    if (!client.dx12ObjectCarriers && (!count || !client.dx12CarrierFilter)) return;
    ++host.active;
    if (client.dx12ObjectCarriers) {
        const auto result = Boundary([&] {
            return client.dx12ObjectCarriers(client.dx12ObjectCarriersUser, project, objects, count, consumed);
        });
        if (result != MMS_OK) std::fill_n(consumed, count, uint8_t{});
    } else {
        for (uint32_t i = 0; i < count; ++i) {
            const auto& object = objects[i];
            if (object.kind != MMS_DX12_OBJECT_ACCESSORY || !(object.flags & MMS_DX12_OBJECT_VISIBLE) ||
                !object.sourcePath || !*object.sourcePath) continue;
            consumed[i] = Boundary([&] {
                return client.dx12CarrierFilter(client.dx12CarrierUser, project, object.sourcePath);
            }) == MMS_OK;
        }
    }
    --host.active;
}
bool Manager::HandleDx12EditorMessage(MSG* message) noexcept {
    const HWND window = impl_->dx12EditorWindow;
    return window && !impl_->closing && message && IsWindow(window) &&
        (message->hwnd == window || IsChild(window, message->hwnd)) && IsDialogMessageW(window, message);
}
MmsResult Manager::SetDx9ValidationContext(std::function<MmsResult(MmsDx9ValidationContextV1&)> provider) {
    if (GetCurrentThreadId() != impl_->thread) return MMS_E_THREAD;
    if (impl_->closing) return MMS_E_NOT_READY;
    if (impl_->active || impl_->dx9ValidationActive) return MMS_E_BUSY;
    impl_->dx9ValidationProvider = std::move(provider);
    return MMS_OK;
}
void Manager::SetSamplerSnapshot(const SamplerDefaults* snapshot) noexcept {
    impl_->samplerSnapshot = snapshot;
}
void Manager::SetDx12ViewportProjectChanged(std::function<bool(bool)> callback) {
    if (GetCurrentThreadId() != impl_->thread || ExecutingCallback()) throw std::invalid_argument("viewport configuration boundary");
    impl_->dx12ViewportProjectChanged = std::move(callback);
}
void Manager::SetViewportBackendControl(std::function<MmsResult(bool)> callback) {
    if (GetCurrentThreadId() != impl_->thread || ExecutingCallback())
        throw std::invalid_argument("viewport configuration boundary");
    impl_->setViewportBackend = std::move(callback);
}
bool Manager::HasDx9MaterialRecorder() const noexcept {
    const auto& host = *impl_;
    return !host.closing && std::any_of(host.instances.begin(), host.instances.end(), [](const auto& client) {
        return client->started && !client->stopping && client->dx9Record;
    });
}
bool Manager::RecordDx9Material(MmsDx9MaterialDrawV1& draw) noexcept {
    auto& host = *impl_;
    if (host.closing || host.active || GetCurrentThreadId() != host.thread) return false;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx9Record) continue;
        if (client->dx9FrameLifecycle && !client->dx9FrameActive) return false;
        draw.h = {sizeof(draw), 1, 0};
        ++host.active;
        const auto result = Boundary([&] { return client->dx9Record(client->dx9User, &draw); });
        --host.active;
        return result == MMS_OK;
    }
    return false;
}
bool Manager::RecordDx9Background(const MmsDx9BackgroundDrawV1& draw) noexcept {
    auto& host = *impl_;
    if (host.closing || host.active || GetCurrentThreadId() != host.thread) return false;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx9Record) continue;
        if (!client->dx9Background || (client->dx9FrameLifecycle && !client->dx9FrameActive)) return false;
        ++host.active;
        const auto result = Boundary([&] { return client->dx9Background(client->dx9BackgroundUser, &draw); });
        --host.active;
        return result == MMS_OK;
    }
    return false;
}
bool Manager::RecordDx9Clear(const MmsDx9ClearV1& clear) noexcept {
    auto& host = *impl_;
    if (host.closing || host.active || GetCurrentThreadId() != host.thread) return false;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx9Record) continue;
        if (!client->dx9Clear) return false;
        ++host.active;
        const auto result = Boundary([&] { return client->dx9Clear(client->dx9ClearUser, &clear); });
        --host.active;
        return result == MMS_OK;
    }
    return false;
}
bool Manager::HasDx9SceneRecorder(uint32_t phase) const noexcept {
    const auto& host = *impl_;
    if (host.closing) return false;
    const auto owner = std::find_if(host.instances.begin(), host.instances.end(), [](const auto& client) {
        return client->started && !client->stopping && client->dx9Record;
    });
    return owner != host.instances.end() && Impl::AcceptsDx9ScenePhase(**owner, phase);
}
bool Manager::RecordDx9Scene(MmsDx9SceneFrameV1& frame, uint32_t phase,
    const MmsDx9ExportContextV1& exportContext) noexcept {
    auto& host = *impl_;
    if (host.closing || host.active || GetCurrentThreadId() != host.thread) return false;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx9Record) continue;
        if (!Impl::AcceptsDx9ScenePhase(*client, phase)) return false;
        if (client->dx9FrameLifecycle && phase != MMS_DX9_SCENE_CAPTURE_FRAME && !client->dx9FrameActive)
            return false;
        frame.h = {sizeof(frame), 1, 0};
        auto current = exportContext;
        current.h = Header<MmsDx9ExportContextV1>();
        current.deviceGeneration = frame.deviceGeneration;
        current.frameSerial = frame.frameSerial;
        client->dx9SceneContext = &current;
        ++host.active;
        const auto result = Boundary([&] { return client->dx9Scene(client->dx9SceneUser, &frame, phase); });
        --host.active;
        client->dx9SceneContext = nullptr;
        if (client->dx9FrameLifecycle) {
            if (phase == MMS_DX9_SCENE_CAPTURE_FRAME) client->dx9FrameActive = result == MMS_OK;
            if (phase == MMS_DX9_SCENE_FRAME_FINISH) client->dx9FrameActive = false;
        }
        return result == MMS_OK;
    }
    return false;
}
MmsResult Manager::RecordDx12ViewportPass(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const MmsSpan& styles, const MmsSpan& materialShadows,
    const MmsDx12SceneTargetsV1& outputs, const MmsSpan& postprocessImages,
    const MmsDx12VideoSampleInfoV1* sample) noexcept {
    if (!HasDx12ViewportPass()) return MMS_E_NOT_READY;
    auto& host = *impl_;
    auto* client = host.ActiveViewportPass();
    if (sample) {
        auto& video = host.dx12Video;
        if (!video.owner || video.generation != frame.deviceGeneration) return MMS_E_NOT_READY;
        client = video.owner;
    }
    return host.InvokeViewport(client, client->dx12Record, client->dx12User, frame, clocks, nullptr, &styles,
        &materialShadows, &outputs, &postprocessImages, sample);
}
MmsResult Manager::RecordDx12ViewportPreprocess(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const Dx12SceneTargetSink* targets,
    const MmsDx12VideoSampleInfoV1* sample) noexcept {
    if (!HasDx12ViewportPass()) return MMS_E_NOT_READY;
    auto& host = *impl_;
    auto* client = host.ActiveViewportPass();
    if (sample) {
        const auto& video = host.dx12Video;
        if (!video.owner || video.generation != frame.deviceGeneration) return MMS_E_NOT_READY;
        client = video.owner;
    }
    if (!client->dx12Preprocess) return MMS_E_NOT_FOUND;
    return host.InvokeViewport(client, client->dx12Preprocess, client->dx12PreprocessUser, frame, clocks, targets,
        nullptr, nullptr, nullptr, nullptr, sample);
}
bool Manager::HasDx12FramePrepare(bool video) const noexcept {
    if (!HasDx12ViewportPass()) return false;
    const auto* client = video ? impl_->dx12Video.owner : impl_->ActiveViewportPass();
    return client && client->dx12FramePrepare;
}
MmsResult Manager::PrepareDx12ViewportFrame(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const Dx12SceneTargetSink* targets,
    const MmsDx12VideoSampleInfoV1* sample) noexcept {
    if (!HasDx12ViewportPass()) return MMS_E_NOT_READY;
    auto& host = *impl_;
    auto* client = host.ActiveViewportPass();
    if (sample) {
        const auto& video = host.dx12Video;
        if (!video.owner || video.generation != frame.deviceGeneration) return MMS_E_NOT_READY;
        client = video.owner;
    }
    if (!client->dx12FramePrepare) return MMS_E_NOT_FOUND;
    return host.InvokeViewport(client, client->dx12FramePrepare, client->dx12FramePrepareUser, frame, clocks, targets,
        nullptr, nullptr, nullptr, nullptr, sample);
}
bool Manager::HasDx12LayerProducers() const noexcept {
    const auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return false;
    return std::any_of(host.instances.begin(), host.instances.end(), [](const auto& client) {
        return client->started && !client->stopping && client->dx12LayerProducer;
    });
}
MmsResult Manager::RecordDx12LayerProducers(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const MmsSpan& styles, const MmsSpan& materialShadows,
    const MmsDx12VideoSampleInfoV1* sample) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
    if (InCallback() || host.closing) return MMS_E_NOT_READY;
    host.dx12LayerProducerClients.clear();
    for (const auto& client : host.instances) {
        if (client->started && !client->stopping && client->dx12LayerProducer)
            host.dx12LayerProducerClients.push_back(client.get());
    }
    if (host.dx12LayerProducerClients.empty()) return MMS_E_NOT_FOUND;
    std::stable_sort(host.dx12LayerProducerClients.begin(), host.dx12LayerProducerClients.end(),
        [](const auto* a, const auto* b) { return a->dx12LayerProducerOrder < b->dx12LayerProducerOrder; });
    bool anyRecorded = false;
    for (auto* client : host.dx12LayerProducerClients) {
        client->dx12LayerProducerGeneration = frame.deviceGeneration;
        const MmsResult r = host.InvokeViewport(client, client->dx12LayerProducer, client->dx12LayerProducerUser,
            frame, clocks, nullptr, &styles, &materialShadows, nullptr, nullptr, sample);
        if (r == MMS_OK) anyRecorded = true;
    }
    return anyRecorded ? MMS_OK : MMS_E_NOT_READY;
}
void Manager::ClearDx12FrameLayers() noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread) return;
    host.dx12FrameLayers.clear();
}
MmsResult Manager::QueryDx12FrameLayer(const char* name, MmsDx12FrameLayerV1& out) const noexcept {
    if (!name || !*name) return MMS_E_ARGUMENT;
    const auto& host = *impl_;
    for (const auto& layer : host.dx12FrameLayers) {
        if (Impl::LayerNameEquals(layer.name, name)) {
            out = layer;
            return MMS_OK;
        }
    }
    return MMS_E_NOT_FOUND;
}
MmsResult Manager::QueryDx12FrameLayers(MmsDx12FrameLayerListV1& out) const noexcept {
    const auto& host = *impl_;
    out = {};
    out.h = MmsHeader{sizeof(MmsDx12FrameLayerListV1), 1, 0};
    const uint32_t count = static_cast<uint32_t>(
        std::min<size_t>(host.dx12FrameLayers.size(), MMS_DX12_FRAME_LAYER_MAX));
    out.count = count;
    for (uint32_t i = 0; i < count; ++i) out.layers[i] = host.dx12FrameLayers[i];
    std::stable_sort(out.layers, out.layers + count,
        [](const MmsDx12FrameLayerV1& a, const MmsDx12FrameLayerV1& b) { return a.order < b.order; });
    return MMS_OK;
}
void Manager::RetireDx12Viewport(uint64_t generation) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || ExecutingCallback()) return;
    for (auto* client : {host.dx12Pass, host.dx12Preview}) {
        if (!client || client->stopping || !client->started) continue;
        ++host.active;
        Boundary([&] { client->dx12Retire(client->dx12User, generation); return MMS_OK; });
        --host.active;
    }
    for (const auto& client : host.instances) {
        if (client->dx12LayerProducerGeneration == generation) host.RetireDx12LayerProducer(*client);
    }
}
bool Manager::HasGpuDx12Deformers(uint32_t stage) const noexcept {
    const auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return false;
    for (const auto& [k, rec] : host.computeDeformers) {
        if (rec.stage == stage && (rec.flags & MMS_DEFORMER_FLAG_GPU_DX12) &&
            rec.evaluateGpuDx12 && rec.owner && !rec.owner->stopping.load()) return true;
    }
    return false;
}
MmsResult Manager::EvaluateGpuDx12Deformers(uint32_t stage, const MmsDx12DeformerFrameV1& frame) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
    if (host.closing || InCallback()) return MMS_E_NOT_READY;
    if (stage < MMS_DEFORMER_STAGE_PRE_SKIN || stage > MMS_DEFORMER_STAGE_POST_PHYSICS ||
        frame.h.size != sizeof(frame) || !frame.device || !frame.commands || !frame.vertexBuffer ||
        !frame.vertexCount || frame.vertexStride < 12u || (frame.rangeCount && !frame.ranges))
        return MMS_E_ARGUMENT;
    if (frame.h.major != 1 || frame.h.minor != 0) return MMS_E_VERSION;
    std::vector<Impl::DeformerRecord> chain;
    for (const auto& [k, rec] : host.computeDeformers) {
        if (rec.stage == stage && (rec.flags & MMS_DEFORMER_FLAG_GPU_DX12) &&
            rec.evaluateGpuDx12 && rec.owner && !rec.owner->stopping.load()) {
            chain.push_back(rec);
        }
    }
    if (chain.empty()) return MMS_OK;
    std::sort(chain.begin(), chain.end(), [](const Impl::DeformerRecord& a, const Impl::DeformerRecord& b) {
        return a.order != b.order ? a.order < b.order : a.handle < b.handle;
    });
    ++host.active;
    MmsResult status = MMS_OK;
    for (size_t idx = 0; idx < chain.size(); ++idx) {
        const auto& rec = chain[idx];
        status = Boundary([&] { return rec.evaluateGpuDx12(rec.context, &frame); });
        if (status != MMS_OK) break;
        if (idx + 1u < chain.size()) {
            D3D12_RESOURCE_BARRIER uav{};
            uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            uav.UAV.pResource = frame.vertexBuffer;
            frame.commands->ResourceBarrier(1, &uav);
        }
    }
    --host.active;
    return status;
}
bool Manager::HasDx12Postprocess(uint32_t exportMode) const noexcept {
    const auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return false;
    if (exportMode && host.dx12Video.generation)
        return host.dx12Video.mode == exportMode && !host.dx12Video.postprocess.empty();
    return std::any_of(host.instances.begin(), host.instances.end(), [exportMode](const auto& client) {
        return Impl::AcceptsPostprocess(*client, exportMode);
    });
}
MmsResult Manager::RecordDx12Postprocess(MmsDx12PostprocessFrameV1 frame,
                                        const Dx12PostprocessCommandSink& sink) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
    if (InCallback() || host.closing) return MMS_E_NOT_READY;
    const bool exporting = frame.exportMode != 0;
    const auto& session = host.dx12Video;
    if (exporting && (session.mode != frame.exportMode || session.generation != frame.deviceGeneration))
        return MMS_E_STALE;
    if (!exporting) {
        const auto prepared = Boundary([&] {
            host.CollectPostprocess(0, host.dx12PostprocessClients);
            return MMS_OK;
        });
        if (prepared != MMS_OK) return prepared;
    }
    const auto& clients = exporting ? session.postprocess : host.dx12PostprocessClients;

    host.dispatchingDx12Postprocess = true;
    ++host.active;
    MmsResult status = MMS_OK;
    for (auto* client : clients) {
        frame.commands = sink.begin(sink.context);
        if (!frame.commands) { status = MMS_E_FAILED; break; }
        frame.h = MmsHeader{sizeof(frame), 1, 0};
        client->dx12PostprocessGeneration = frame.deviceGeneration;
        const auto result = Boundary([&] {
            Dx12ReadbackHost::Callback readback(client->readback, frame.commands);
            return client->dx12Postprocess(client->dx12PostprocessUser, &frame);
        });
        const bool published = sink.finish(sink.context, result == MMS_OK);
        if (exporting && !published) { status = result == MMS_OK ? MMS_E_FAILED : result; break; }
    }
    --host.active;
    host.dispatchingDx12Postprocess = false;
    return status;
}
void Manager::RetireDx12Postprocess(uint64_t generation) noexcept {
    auto& host = *impl_;
    if (!generation || GetCurrentThreadId() != host.thread || ExecutingCallback()) return;
    for (const auto& client : host.instances)
        if (client->dx12PostprocessGeneration == generation) host.RetireDx12Postprocess(*client);
}
void Manager::SetDx12MaterialRedraw(std::function<bool()> callback) {
    if (GetCurrentThreadId() != impl_->thread || ExecutingCallback()) throw std::invalid_argument("material redraw boundary");
    impl_->dx12MaterialRedraw = std::move(callback);
}
bool Manager::HasDx12MaterialSelectors(std::uint32_t) const noexcept {
    const auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return false;
    for (const auto& client : host.instances)
        if (client->started && !client->stopping && client->dx12MaterialSelect) return true;
    return false;
}
ID3D12PipelineState* Manager::SelectDx12Material(const MmsDx12MaterialDrawV1& draw,
                                                bool* programReady, std::uint32_t) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return nullptr;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx12MaterialSelect) continue;
        if (programReady) *programReady = false;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> replacement;
        host.selectingDx12Material = true;
        ++host.active;
        const auto result = Boundary([&] {
            Dx12ReadbackHost::Callback readback(client->readback);
            return client->dx12MaterialSelect(client->dx12MaterialUser, &draw, replacement.GetAddressOf());
        });
        --host.active;
        host.selectingDx12Material = false;
        if (programReady && *programReady) {
            if (result == MMS_OK && !replacement) return nullptr;
            *programReady = false;
        }
        if (result != MMS_OK || !replacement) continue;
        Microsoft::WRL::ComPtr<ID3D12Device> device;
        if (SUCCEEDED(replacement->GetDevice(IID_PPV_ARGS(&device))) && device.Get() == draw.device)
            return replacement.Detach();
    }
    return nullptr;
}
MmsResult Manager::SaveUiPreferences() { return impl_->SavePreferences(); }
StorageStore& Manager::Storage() { return impl_->storage; }
bool Manager::ExecutingCallback() const { return impl_->active != 0 || physics_solver::Busy() || impl_->render.InCallback() || impl_->notifyingEdit || impl_->registry.InCallback() || impl_->storage.InCallback() ||
    (impl_->edits && impl_->edits->InCallback()); }
bool Manager::InCallback() const { return ExecutingCallback() || impl_->storage.Prepared(); }
std::vector<PluginStatus> Manager::Status() const { auto result = impl_->failed; for (const auto& i : impl_->instances) result.push_back(i->status); return result; }
}
