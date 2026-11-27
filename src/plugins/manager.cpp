#include "manager.hpp"
#include "dx12_postprocess_host.hpp"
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
#include "mikumikustudio/plugin_runtime.hpp"
#include <mms/dx12_material.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>
#include <utility>

namespace mikumikustudio::plugins {
namespace {
constexpr uint32_t kDx12VideoExportModes = MMS_DX12_VIDEO_EXPORT_OPAQUE | MMS_DX12_VIDEO_EXPORT_ALPHA |
    MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE | MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA |
    MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE | MMS_DX12_VIDEO_EXPORT_STILL_ALPHA;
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
        bool dx9SceneDispatching = false;
        MmsDx12ViewportRecordV1 dx12Record = nullptr, dx12Preprocess = nullptr;
        MmsDx12ViewportRecordV1 dx12FramePrepare = nullptr;
        void* dx12PreprocessUser = nullptr;
        void* dx12FramePrepareUser = nullptr;
        uint32_t dx12VideoModes = 0;
        MmsDx12ViewportRetireV1 dx12Retire = nullptr;
        void* dx12User = nullptr;
        MmsDx12ViewportCarrierV1 dx12CarrierFilter = nullptr;
        void* dx12CarrierUser = nullptr;
        MmsDx12ViewportObjectCarriersV1 dx12ObjectCarriers = nullptr;
        void* dx12ObjectCarriersUser = nullptr;
        MmsDx12MaterialSelectV1 dx12MaterialSelect = nullptr;
        uint32_t dx12MaterialMinor = 0;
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
        bool started = false, stopFailed = false, stopSucceeded = false;
        // Last device notification this plugin was given. RecordDevice* never
        // touches these; only FlushDeviceEvents advances a cursor, right before
        // the matching onEvent call, so an exception still counts as attempted.
        uint64_t deviceLossEpoch = 0, deviceRestoredGeneration = 0;
        std::vector<std::string> dependencies;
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
    DWORD thread = GetCurrentThreadId();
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
    std::function<MmsResult(bool)> setViewportBackend;
    HWND dx12EditorWindow = nullptr;
    Instance* dx12EditorOwner = nullptr;
    std::function<bool()> dx12MaterialRedraw;
    bool selectingDx12Material = false;
    bool dispatchingDx12Postprocess = false;
    std::vector<Instance*> dx12PostprocessClients;
    static MmsResult SetDx12MaterialSelector(void* context, MmsDx12MaterialSelectV1 select,
                                            void* user, uint32_t minor) {
        auto& client = *static_cast<Instance*>(context);
        auto& host = *client.host;
        if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
        if (host.closing || client.stopping) return MMS_E_NOT_READY;
        if (host.selectingDx12Material || host.dispatchingDx12Postprocess) return MMS_E_BUSY;
        client.dx12MaterialSelect = select;
        client.dx12MaterialUser = select ? user : nullptr;
        client.dx12MaterialMinor = select ? minor : 0;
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
    std::vector<PluginStatus> failed;
    std::mutex mutex;
    std::map<MmsHandle, std::shared_ptr<Task>> tasks;
    uint64_t nextTask = 1, sequence = 1;
    HWND wake = nullptr;
    bool closing = false, draining = false, sending = false;
    unsigned active = 0;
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
    ~Impl() { if (wake) DestroyWindow(wake); }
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
        if (client.dx9FrameActive || (client.dx9SceneDispatching &&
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
        if (client.dx9FrameActive || (client.dx9FrameLifecycle && client.dx9SceneDispatching)) return MMS_E_BUSY;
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
        if (client.dx9FrameActive || client.dx9SceneDispatching) return MMS_E_BUSY;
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
        if (id == MMS_MESH_EXPORT_SERVICE && evaluations && evaluations->SupportsMeshExport()) {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
#if !MMD_ORIGINAL_PROFILE
            if (minor == 5 && i.evaluation.simulation && evaluations->SupportsPlaybackProjectCache())
                return Table(major, 0, bytes, out, evaluations->MeshExportApi15(i.evaluation));
            if (minor == 4 && i.evaluation.simulation && evaluations->SupportsAccessoryProjectCache())
                return Table(major, 0, bytes, out, evaluations->MeshExportApi14(i.evaluation));
            if (minor == 3 && i.evaluation.simulation && evaluations->SupportsProjectMeshCache())
                return Table(major, 0, bytes, out, evaluations->MeshExportApi13(i.evaluation));
            if (minor == 2 && i.evaluation.simulation)
                return Table(major, 0, bytes, out, evaluations->MeshExportApi12(i.evaluation));
#endif
            if (minor == 1) return Table(major, 0, bytes, out, evaluations->MeshExportApi11(i.evaluation));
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
        if (id == MMS_DX9_MATERIAL_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (minor == MMS_DX9_MATERIAL_CLEAR_SERVICE_MINOR) {
                const MmsDx9MaterialApiV1_6 api{
                    {{{sizeof(api), 1, MMS_DX9_MATERIAL_CLEAR_SERVICE_MINOR}, &i, SetDx9MaterialRecorder<4>},
                        SetDx9BackgroundRecorder}, SetDx9ClearRecorder};
                return Table(major, 0, bytes, out, api);
            }
            if (minor == MMS_DX9_MATERIAL_BACKGROUND_SERVICE_MINOR) {
                const MmsDx9MaterialApiV1_5 api{
                    {{sizeof(api), 1, MMS_DX9_MATERIAL_BACKGROUND_SERVICE_MINOR}, &i, SetDx9MaterialRecorder<4>},
                    SetDx9BackgroundRecorder};
                return Table(major, 0, bytes, out, api);
            }
            if (minor > MMS_DX9_MATERIAL_MME_COUNTS_SERVICE_MINOR) return MMS_E_VERSION;
            const MmsDx9MaterialApiV1 api{{sizeof(api), 1, static_cast<uint16_t>(minor)}, &i,
                minor == MMS_DX9_MATERIAL_MME_COUNTS_SERVICE_MINOR ? SetDx9MaterialRecorder<4> :
                minor == MMS_DX9_MATERIAL_MME_FLAGS_SERVICE_MINOR ? SetDx9MaterialRecorder<3> :
                minor == MMS_DX9_MATERIAL_MME_COLORS_SERVICE_MINOR ? SetDx9MaterialRecorder<2> :
                minor == MMS_DX9_MATERIAL_ZPLOT_SERVICE_MINOR ? SetDx9MaterialRecorder<1> : SetDx9MaterialRecorder<0>};
            return Table(major, 0, bytes, out, api);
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
                    if (client.dx9FrameActive || (client.dx9FrameLifecycle && client.dx9SceneDispatching)) return MMS_E_BUSY;
                    client.dx9Scene = record;
                    client.dx9SceneUser = record ? user : nullptr;
                    if (!record) {
                        client.dx9SceneFrameCapture = client.dx9SceneCarrierCapture = false;
                        client.dx9FrameLifecycle = false;
                        client.dx9EffectInputs = false;
                        client.dx9SceneMaterialNames = false;
                    }
                    return MMS_OK;
                }};
            if (minor >= MMS_DX9_SCENE_FRAME_CAPTURE_MINOR && minor <= MMS_DX9_SCENE_MATERIAL_NAMES_SERVICE_MINOR) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsDx9SceneApiV1_1)) return MMS_E_ARGUMENT;
                MmsDx9SceneApiV1_1 extended{api,
                    SetDx9SceneCapture<&Instance::dx9SceneFrameCapture>};
                if (minor >= MMS_DX9_SCENE_CARRIER_CAPTURE_MINOR) {
                    if (bytes < sizeof(MmsDx9SceneApiV1_2)) return MMS_E_ARGUMENT;
                    MmsDx9SceneApiV1_2 carrier{extended, SetDx9SceneCapture<&Instance::dx9SceneCarrierCapture>};
                    if (minor >= MMS_DX9_SCENE_FRAME_LIFECYCLE_SERVICE_MINOR) {
                        if (bytes < sizeof(MmsDx9SceneApiV1_3)) return MMS_E_ARGUMENT;
                        MmsDx9SceneApiV1_3 lifecycle{carrier, SetDx9SceneCapture<&Instance::dx9FrameLifecycle>};
                        if (minor >= MMS_DX9_SCENE_EFFECT_INPUTS_SERVICE_MINOR) {
                            if (bytes < sizeof(MmsDx9SceneApiV1_4)) return MMS_E_ARGUMENT;
                            MmsDx9SceneApiV1_4 inputs{lifecycle, SetDx9SceneCapture<&Instance::dx9EffectInputs>};
                            if (minor == MMS_DX9_SCENE_MATERIAL_NAMES_SERVICE_MINOR) {
                                if (bytes < sizeof(MmsDx9SceneApiV1_5)) return MMS_E_ARGUMENT;
                                MmsDx9SceneApiV1_5 names{inputs, SetDx9SceneCapture<&Instance::dx9SceneMaterialNames>};
                                names.effect.lifecycle.carriers.frame.base.h = {sizeof(names), 1, MMS_DX9_SCENE_MATERIAL_NAMES_SERVICE_MINOR};
                                std::memcpy(out, &names, sizeof(names));
                                return MMS_OK;
                            }
                            inputs.lifecycle.carriers.frame.base.h = {sizeof(inputs), 1, MMS_DX9_SCENE_EFFECT_INPUTS_SERVICE_MINOR};
                            std::memcpy(out, &inputs, sizeof(inputs));
                            return MMS_OK;
                        }
                        lifecycle.carriers.frame.base.h = {sizeof(lifecycle), 1, MMS_DX9_SCENE_FRAME_LIFECYCLE_SERVICE_MINOR};
                        std::memcpy(out, &lifecycle, sizeof(lifecycle));
                        return MMS_OK;
                    }
                    carrier.frame.base.h = {sizeof(carrier), 1, MMS_DX9_SCENE_CARRIER_CAPTURE_MINOR};
                    std::memcpy(out, &carrier, sizeof(carrier));
                    return MMS_OK;
                }
                extended.base.h = {sizeof(extended), 1, MMS_DX9_SCENE_FRAME_CAPTURE_MINOR};
                std::memcpy(out, &extended, sizeof(extended));
                return MMS_OK;
            }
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
                }};
            if (minor == MMS_DX12_POSTPROCESS_EXPORT_MINOR) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsDx12PostprocessApiV1_1)) return MMS_E_ARGUMENT;
                MmsDx12PostprocessApiV1_1 extended{api,
                    [](void* context, int32_t order, uint32_t flags, uint32_t modes, MmsDx12PostprocessRecordV1 record,
                       MmsDx12PostprocessRetireV1 retire, void* user) -> MmsResult {
                        return SetDx12Postprocess(context, order, flags, modes, record, retire, user,
                            MMS_DX12_POSTPROCESS_EXPORT_MINOR);
                    },
                    [](void* context, MmsDx12PostprocessModesV1* modes) -> MmsResult {
                        if (!context || !modes) return MMS_E_ARGUMENT;
                        const auto& client = *static_cast<Instance*>(context);
                        if (GetCurrentThreadId() != client.host->thread) return MMS_E_THREAD;
                        if (client.host->closing || client.stopping) return MMS_E_NOT_READY;
                        *modes = {kDx12VideoExportModes, client.dx12PostprocessExportModes, client.dx12PostprocessFlags, 0};
                        return MMS_OK;
                    }};
                extended.preview.h = {sizeof(extended), 1, MMS_DX12_POSTPROCESS_EXPORT_MINOR};
                std::memcpy(out, &extended, sizeof(extended));
                return MMS_OK;
            }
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
        if (id == "mms.ui.layout.session") {
            if (major != 1 || minor > 2) return MMS_E_VERSION;
            if (minor == 2) {
                if (!out || bytes < sizeof(MmsUiLayoutSessionApiV1_2)) return MMS_E_ARGUMENT;
                const auto api = registry.LayoutSessionApi12(i.ui);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (!out || bytes < sizeof(MmsUiLayoutSessionApiV1)) return MMS_E_ARGUMENT;
            const auto api = registry.LayoutSessionApi(i.ui, minor);
            std::memcpy(out, &api, sizeof(api)); return MMS_OK;
        }
        if (id == "mms.ui.layout") {
            if (minor == 1) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsUiLayoutApiV1_1)) return MMS_E_ARGUMENT;
                const auto api = registry.LayoutHistoryApi(i.ui);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            return Table(major, minor, bytes, out, registry.LayoutApi(i.ui));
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
            if (minor == 1) {
                if (!out || bytes < sizeof(MmsUiRefreshSubscriptionApiV1_1)) return MMS_E_ARGUMENT;
                if (major != 1) return MMS_E_VERSION;
                const auto api = registry.Refresh().Bindings().ScopedSubscriptionApi(i.refresh);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            return Table(major, minor, bytes, out, registry.Refresh().Bindings().SubscriptionApi(i.refresh));
        }
        if (id == "mms.ui.refresh.property") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            if (minor == 1) {
                if (!out || bytes < sizeof(MmsUiPropertyRefreshApiV1_1)) return MMS_E_ARGUMENT;
                if (major != 1) return MMS_E_VERSION;
                const auto api = registry.Refresh().PropertyRefresh().ScopedApi(i.refresh);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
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
                &SimulationCall<&Store::Destroy>};
            if (minor >= MMS_PHYSICS_SIMULATION_PROJECT_MINOR && minor <= MMS_PHYSICS_SIMULATION_BAKE_JOBS_MINOR) {
                if (major != 1 || !captureSimulation || !evaluations) return MMS_E_VERSION;
                auto base = api;
                base.h = {sizeof(MmsPhysicsSimulationApiV1_1), 1, MMS_PHYSICS_SIMULATION_PROJECT_MINOR};
                MmsPhysicsSimulationApiV1_1 project{base,
                    [](void* context, const MmsPhysicsSimulationConfigV1* cfg, MmsHandle* result) -> MmsResult {
                        return Boundary([&]() -> MmsResult {
                            if (!context) return MMS_E_ARGUMENT;
                            auto& client = *static_cast<Instance*>(context);
                            if (const auto access = PhysicsAccess(client); access != MMS_OK) return access;
                            auto& host = *client.host;
                            return host.simulation.CreateFromProject(&client, cfg, result, host.captureSimulation);
                        });
                    },
                    &SimulationCall<&Store::DescribeProject>, &SimulationCall<&Store::ReadBinding>,
                    &SimulationTickFromFrame<false>};
                if (minor == MMS_PHYSICS_SIMULATION_PROJECT_MINOR)
                    return Table(major, 0, bytes, out, project);
                MmsPhysicsSimulationApiV1_2 pose{project, &SimulationTickFromFrame<true>};
                pose.base.base.h = {sizeof(MmsPhysicsSimulationApiV1_2), 1, MMS_PHYSICS_SIMULATION_POSE_MINOR};
                if (minor == MMS_PHYSICS_SIMULATION_POSE_MINOR)
                    return Table(major, 0, bytes, out, pose);
                pose.base.base.h = {sizeof(MmsPhysicsSimulationApiV1_3), 1, MMS_PHYSICS_SIMULATION_BONE_MINOR};
                MmsPhysicsSimulationApiV1_3 feedback{pose, &SimulationReadBoneSeed};
                if (minor == MMS_PHYSICS_SIMULATION_BONE_MINOR)
                    return Table(major, 0, bytes, out, feedback);
                feedback.base.base.base.h = {sizeof(MmsPhysicsSimulationApiV1_4), 1, MMS_PHYSICS_SIMULATION_EVALUATE_MINOR};
                MmsPhysicsSimulationApiV1_4 evaluate{feedback, &SimulationEvaluatePose};
                if (minor == MMS_PHYSICS_SIMULATION_EVALUATE_MINOR)
                    return Table(major, 0, bytes, out, evaluate);
                evaluate.base.base.base.base.h = {sizeof(MmsPhysicsSimulationApiV1_5), 1,
                    MMS_PHYSICS_SIMULATION_BAKE_KEYS_MINOR};
                MmsPhysicsSimulationApiV1_5 bake{evaluate, &SimulationReadBakedBoneKey};
                if (minor == MMS_PHYSICS_SIMULATION_BAKE_KEYS_MINOR)
                    return Table(major, 0, bytes, out, bake);
                bake.base.base.base.base.base.h = {sizeof(MmsPhysicsSimulationApiV1_6), 1,
                    MMS_PHYSICS_SIMULATION_BAKE_JOBS_MINOR};
                const MmsPhysicsSimulationApiV1_6 jobs{bake, &SimulationCall<&Store::BakeCapabilities>,
                    &SimulationSubmitBake, &SimulationCall<&Store::QueryBake>, &SimulationCall<&Store::CancelBake>,
                    &SimulationCall<&Store::ReadBakeTracks>, &SimulationCall<&Store::ReadBakeKeys>,
                    &SimulationCall<&Store::ReleaseBake>};
                return Table(major, 0, bytes, out, jobs);
            }
            return Table(major, minor, bytes, out, api);
        }
        if (id == MMS_PHYSICS_BACKEND_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (minor > MMS_PHYSICS_BACKEND_MESH_MINOR) return MMS_E_VERSION;
            const MmsPhysicsBackendApiV1 api{{sizeof(MmsPhysicsBackendApiV1), 1, static_cast<uint16_t>(minor)}, &i,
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
        if (id == MMS_DX12_MATERIAL_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (major != 1 || minor > MMS_DX12_MATERIAL_EXTENDED_SCRIPT_MINOR) return MMS_E_VERSION;
            const auto setLegacy = [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                return SetDx12MaterialSelector(context, select, user, 0);
            };
            const MmsDx12MaterialApiV1 api{{sizeof(MmsDx12MaterialApiV1), 1, 0}, &i, setLegacy,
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
            if (!minor) return Table(major, minor, bytes, out, api);
            MmsDx12MaterialApiV1_1 extended{api,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_PROGRAM_MINOR);
                }};
            extended.base.h = {sizeof(extended), 1, MMS_DX12_MATERIAL_PROGRAM_MINOR};
            const MmsDx12MaterialApiV1_2 script{extended,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_SCRIPT_MINOR);
                }};
            const MmsDx12MaterialApiV1_3 uniforms{script,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_UNIFORMS_MINOR);
                }};
            const MmsDx12MaterialApiV1_4 drawState{uniforms,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_DRAW_STATE_MINOR);
                }};
            const MmsDx12MaterialApiV1_5 zplot{drawState,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_ZPLOT_MINOR);
                }};
            const MmsDx12MaterialApiV1_6 gpu{zplot,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_GPU_UNIFORMS_MINOR);
                }};
            const MmsDx12MaterialApiV1_7 modulation{gpu,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_TEXTURE_MODULATION_MINOR);
                }};
            const MmsDx12MaterialApiV1_8 edgeColor{modulation,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_EDGE_COLOR_MINOR);
                }};
            const MmsDx12MaterialApiV1_9 groundShadow{edgeColor,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_GROUND_SHADOW_COLOR_MINOR);
                }};
            const MmsDx12MaterialApiV1_10 mmeColors{groundShadow,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_MME_COLORS_MINOR);
                }};
            const MmsDx12MaterialApiV1_11 mmeCounts{mmeColors,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_MME_COUNTS_MINOR);
                }};
            const MmsDx12MaterialApiV1_12 mmeModulation{mmeCounts,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_MME_MODULATION_MINOR);
                }};
            const MmsDx12MaterialApiV1_20 extendedScript{mmeModulation,
                [](void* context, MmsDx12MaterialSelectV1 select, void* user) -> MmsResult {
                    return SetDx12MaterialSelector(context, select, user, MMS_DX12_MATERIAL_EXTENDED_SCRIPT_MINOR);
                }};
            const auto size = minor == MMS_DX12_MATERIAL_PROGRAM_MINOR ? sizeof(extended) :
                minor == MMS_DX12_MATERIAL_SCRIPT_MINOR ? sizeof(script) :
                minor == MMS_DX12_MATERIAL_UNIFORMS_MINOR ? sizeof(uniforms) :
                minor == MMS_DX12_MATERIAL_DRAW_STATE_MINOR ? sizeof(drawState) :
                minor == MMS_DX12_MATERIAL_ZPLOT_MINOR ? sizeof(zplot) :
                minor == MMS_DX12_MATERIAL_GPU_UNIFORMS_MINOR ? sizeof(gpu) :
                minor == MMS_DX12_MATERIAL_TEXTURE_MODULATION_MINOR ? sizeof(modulation) :
                minor == MMS_DX12_MATERIAL_EDGE_COLOR_MINOR ? sizeof(edgeColor) :
                minor == MMS_DX12_MATERIAL_GROUND_SHADOW_COLOR_MINOR ? sizeof(groundShadow) :
                minor == MMS_DX12_MATERIAL_MME_COLORS_MINOR ? sizeof(mmeColors) :
                minor == MMS_DX12_MATERIAL_MME_COUNTS_MINOR ? sizeof(mmeCounts) :
                minor < MMS_DX12_MATERIAL_EXTENDED_SCRIPT_MINOR ? sizeof(mmeModulation) : sizeof(extendedScript);
            if (!out || bytes < size) return MMS_E_ARGUMENT;
            std::memcpy(out, &extendedScript, size);
            *static_cast<MmsHeader*>(out) = {static_cast<uint32_t>(size), 1, static_cast<uint16_t>(minor)};
            return MMS_OK;
        }
        if (id == MMS_DX12_VIEWPORT_SERVICE) {
            if (closing || i.stopping) return MMS_E_NOT_READY;
            if (major != 1 || minor > MMS_DX12_VIEWPORT_SCENE_SAMPLES_MINOR) return MMS_E_VERSION;
            const bool projectPreview = minor >= MMS_DX12_VIEWPORT_PROJECT_PREVIEW_MINOR;
            const uint32_t size = minor >= MMS_DX12_VIEWPORT_SCENE_SAMPLES_MINOR ? sizeof(MmsDx12ViewportApiV1_39) :
                minor >= MMS_DX12_VIEWPORT_MATERIAL_SHADOWS_MINOR ? sizeof(MmsDx12ViewportApiV1_38) :
                minor >= MMS_DX12_VIEWPORT_MAIN_STENCIL_MINOR ? sizeof(MmsDx12ViewportApiV1_32) :
                minor >= MMS_DX12_VIEWPORT_DRAW_MATERIALS_MINOR ? sizeof(MmsDx12ViewportApiV1_26) :
                minor == MMS_DX12_VIEWPORT_IMAGE_SEQUENCE_MINOR ? sizeof(MmsDx12ViewportApiV1_25) :
                minor == MMS_DX12_VIEWPORT_VIDEO_MODES_MINOR ? sizeof(MmsDx12ViewportApiV1_24) :
                minor == MMS_DX12_VIEWPORT_TEXTURE_MODULATION_MINOR ? sizeof(MmsDx12ViewportApiV1_23) :
                minor == MMS_DX12_VIEWPORT_FRAME_PREPARE_MINOR ? sizeof(MmsDx12ViewportApiV1_22) :
                minor == MMS_DX12_VIEWPORT_VIDEO_SAMPLE_INFO_MINOR ? sizeof(MmsDx12ViewportApiV1_21) :
                minor == MMS_DX12_VIEWPORT_ASSIGNMENT_MATERIALS_MINOR ? sizeof(MmsDx12ViewportApiV1_20) :
                minor == MMS_DX12_VIEWPORT_ASSET_COMMANDS_MINOR ? sizeof(MmsDx12ViewportApiV1_19) :
                minor == MMS_DX12_VIEWPORT_POSTPROCESS_IMAGES_MINOR ? sizeof(MmsDx12ViewportApiV1_18) :
                minor == MMS_DX12_VIEWPORT_OBJECT_CARRIERS_MINOR ? sizeof(MmsDx12ViewportApiV1_17) :
                minor == MMS_DX12_VIEWPORT_SCENE_OUTPUTS_MINOR ? sizeof(MmsDx12ViewportApiV1_16) :
                minor == MMS_DX12_VIEWPORT_OFFSCREEN_TARGETS_MINOR ? sizeof(MmsDx12ViewportApiV1_15) :
                minor == MMS_DX12_VIEWPORT_SCENE_STATE_MINOR ? sizeof(MmsDx12ViewportApiV1_14) :
                minor == MMS_DX12_VIEWPORT_MATERIAL_STYLES_MINOR ? sizeof(MmsDx12ViewportApiV1_13) :
                minor == MMS_DX12_VIEWPORT_SCENE_TARGETS_MINOR ? sizeof(MmsDx12ViewportApiV1_12) :
                minor == MMS_DX12_VIEWPORT_EFFECT_CLOCKS_MINOR ? sizeof(MmsDx12ViewportApiV1_11) :
                minor == MMS_DX12_VIEWPORT_PREPROCESS_MINOR ? sizeof(MmsDx12ViewportApiV1_10) :
                minor == MMS_DX12_VIEWPORT_VIDEO_EXPORT_MINOR ? sizeof(MmsDx12ViewportApiV1_9) :
                minor >= MMS_DX12_VIEWPORT_OFFSCREEN_MINOR ? sizeof(MmsDx12ViewportApiV1_7) :
                minor == MMS_DX12_VIEWPORT_PRIORITY_PREVIEW_MINOR ? sizeof(MmsDx12ViewportApiV1_6) :
                minor == MMS_DX12_VIEWPORT_LIVE_PREVIEW_MINOR ? sizeof(MmsDx12ViewportApiV1_5) :
                projectPreview ? sizeof(MmsDx12ViewportApiV1_4) : sizeof(MmsDx12ViewportApiV1);
            if (!out || bytes < size) return MMS_E_ARGUMENT;
            const MmsDx12ViewportApiV1_7 api{{{{{{size, 1, static_cast<uint16_t>(minor)}, &i,
                [](void* context, MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    return host.SetViewportPass(client, host.dx12Pass, host.dx12Preview, record, retire, user);
                }}, [](void* context) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping || host.storage.Prepared()) return MMS_E_NOT_READY;
                    return Boundary([&] {
                        return host.dx12ViewportProjectChanged && host.dx12ViewportProjectChanged(true)
                            ? MMS_OK : MMS_E_NOT_READY;
                    });
                }}, [](void* context) -> MmsResult {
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
                }}, [](void* context, MmsDx12ViewportRecordV1 record, MmsDx12ViewportRetireV1 retire, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    return host.SetViewportPass(client, host.dx12Preview, host.dx12Pass, record, retire, user);
                }}, [](void* context, MmsDx12ViewportCarrierV1 filter, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12CarrierFilter = filter;
                    client.dx12CarrierUser = filter ? user : nullptr;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_9 video{api, [](void* context, uint32_t enabled) -> MmsResult {
                auto& client = *static_cast<Instance*>(context);
                auto& host = *client.host;
                if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                if (host.closing || client.stopping) return MMS_E_NOT_READY;
                if (enabled > 1) return MMS_E_ARGUMENT;
                if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                client.dx12VideoModes = (client.dx12VideoModes & ~MMS_DX12_VIDEO_EXPORT_OPAQUE) |
                    (enabled ? MMS_DX12_VIDEO_EXPORT_OPAQUE : 0u);
                return MMS_OK;
            }};
            const MmsDx12ViewportApiV1_10 preprocess{video,
                [](void* context, MmsDx12ViewportRecordV1 record, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12Preprocess = record;
                    client.dx12PreprocessUser = record ? user : nullptr;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_11 timing{preprocess,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12EffectClocksV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame) return MMS_E_NOT_READY;
                    *out = *callback.clocks;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_12 targets{timing,
                [](void* context, const MmsDx12ViewportFrameV1* frame, const MmsDx12SceneTargetsV1* request) -> MmsResult {
                    if (!frame || !request) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets || !callback.targets->set)
                        return MMS_E_NOT_READY;
                    return callback.targets->set(callback.targets->context, *request);
                }};
            const MmsDx12ViewportApiV1_13 styles{targets,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.styles)
                        return MMS_E_NOT_READY;
                    *out = *callback.styles;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_14 sceneState{styles,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12SceneStateV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets)
                        return MMS_E_NOT_READY;
                    *out = callback.targets->initial;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_15 offscreenTargets{sceneState,
                minor >= MMS_DX12_VIEWPORT_EXTENDED_SCRIPT_MINOR ? MMS_DX12_OFFSCREEN_PASS_EXTENDED_SCRIPT_CARRIER_MINOR :
                minor >= MMS_DX12_VIEWPORT_MME_MODULATION_MINOR ? MMS_DX12_OFFSCREEN_PASS_MME_MODULATION_CARRIER_MINOR :
                minor >= MMS_DX12_VIEWPORT_MME_COUNTS_MINOR ? MMS_DX12_OFFSCREEN_PASS_MME_COUNTS_CARRIER_MINOR :
                minor >= MMS_DX12_VIEWPORT_MME_COLORS_MINOR ? MMS_DX12_OFFSCREEN_PASS_MME_COLORS_MINOR :
                minor >= MMS_DX12_VIEWPORT_GROUND_SHADOW_COLOR_MINOR ? MMS_DX12_OFFSCREEN_PASS_GROUND_SHADOW_COLOR_MINOR :
                minor >= MMS_DX12_VIEWPORT_EDGE_COLOR_MINOR ? MMS_DX12_OFFSCREEN_PASS_EDGE_COLOR_MINOR :
                minor >= MMS_DX12_VIEWPORT_TEXTURE_MODULATION_MINOR ? MMS_DX12_OFFSCREEN_PASS_TEXTURE_MODULATION_CARRIER_MINOR :
                minor >= MMS_DX12_VIEWPORT_ASSET_COMMANDS_MINOR ? MMS_DX12_OFFSCREEN_PASS_GPU_CARRIER_MINOR :
                minor >= MMS_DX12_VIEWPORT_OBJECT_CARRIERS_MINOR ?
                    MMS_DX12_OFFSCREEN_PASS_CARRIER_MINOR : MMS_DX12_OFFSCREEN_PASS_SHADOW_MINOR};
            const MmsDx12ViewportApiV1_16 sceneOutputs{offscreenTargets,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12SceneTargetsV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.outputs)
                        return MMS_E_NOT_READY;
                    *out = *callback.outputs;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_17 carriers{sceneOutputs,
                [](void* context, MmsDx12ViewportObjectCarriersV1 filter, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12ObjectCarriers = filter;
                    client.dx12ObjectCarriersUser = filter ? user : nullptr;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_18 postprocess{carriers,
                [](void* context, const MmsDx12ViewportFrameV1* frame, const MmsDx12PostprocessImageV1* images,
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
                },
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.postprocessImages)
                        return MMS_E_NOT_READY;
                    *out = *callback.postprocessImages;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_19 assets{postprocess,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12GeometryAssetCommandsV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readAssetCommands) return MMS_E_NOT_READY;
                    return callback.targets->readAssetCommands(callback.targets->context, out);
                }};
            const MmsDx12ViewportApiV1_20 assignments{assets,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readAssignmentMaterialCounts) return MMS_E_NOT_READY;
                    return callback.targets->readAssignmentMaterialCounts(callback.targets->context, out);
                }};
            const MmsDx12ViewportApiV1_21 videoSample{assignments,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsDx12VideoSampleInfoV1* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame) return MMS_E_NOT_READY;
                    if (!callback.video) return MMS_E_NOT_FOUND;
                    *out = *callback.video;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_22 framePrepare{videoSample,
                [](void* context, MmsDx12ViewportRecordV1 callback, void* user) -> MmsResult {
                    auto& client = *static_cast<Instance*>(context);
                    auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    if (host.dx12Video.owner == &client) return MMS_E_BUSY;
                    client.dx12FramePrepare = callback;
                    client.dx12FramePrepareUser = callback ? user : nullptr;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_23 modulation{framePrepare,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readCarrierTextureModulations) return MMS_E_NOT_READY;
                    return callback.targets->readCarrierTextureModulations(callback.targets->context, out);
                }};
            const MmsDx12ViewportApiV1_24 videoModes{modulation,
                [](void* context, uint32_t modes) -> MmsResult {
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
                }};
            const MmsDx12ViewportApiV1_25 sequence{videoModes,
                [](void* context, MmsDx12VideoExportModesV1* out) -> MmsResult {
                    if (!out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    if (host.closing || client.stopping) return MMS_E_NOT_READY;
                    *out = {kDx12VideoExportModes, client.dx12VideoModes};
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_26 drawMaterials{sequence,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->readDrawMaterialCounts) return MMS_E_NOT_READY;
                    return callback.targets->readDrawMaterialCounts(callback.targets->context, out);
                }};
            const MmsDx12ViewportApiV1_32 mainStencil{drawMaterials,
                [](void* context, const MmsDx12ViewportFrameV1* frame) -> MmsResult {
                    if (!frame) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->requestMainStencil) return MMS_E_NOT_READY;
                    return callback.targets->requestMainStencil(callback.targets->context);
                }};
            const MmsDx12ViewportApiV1_38 materialShadows{mainStencil,
                [](void* context, const MmsDx12ViewportFrameV1* frame, MmsSpan* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.materialShadows)
                        return MMS_E_NOT_READY;
                    *out = *callback.materialShadows;
                    return MMS_OK;
                }};
            const MmsDx12ViewportApiV1_39 sceneSamples{materialShadows,
                [](void* context, const MmsDx12ViewportFrameV1* frame, DXGI_SAMPLE_DESC* out) -> MmsResult {
                    if (!frame || !out) return MMS_E_ARGUMENT;
                    const auto& client = *static_cast<Instance*>(context);
                    const auto& host = *client.host;
                    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
                    const auto& callback = host.dx12Callback;
                    if (callback.client != &client || callback.frame != frame || !callback.targets ||
                        !callback.targets->sceneSamples.Count) return MMS_E_NOT_READY;
                    *out = callback.targets->sceneSamples;
                    return MMS_OK;
                }};
            std::memcpy(out, &sceneSamples, size);
            return MMS_OK;
        }
#endif
        if (id == "mms.render") {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            if (minor == 2) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsRenderApiV1_2)) return MMS_E_ARGUMENT;
                const auto api = render.Api12(i.render);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 1) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsRenderApiV1_1)) return MMS_E_ARGUMENT;
                const auto api = render.Api11(i.render);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            return Table(major, minor, bytes, out, render.Api(i.render));
        }
        if (id == "mms.scene.evaluate" && evaluations) {
            if (closing || i.stopping.load()) return MMS_E_NOT_READY;
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_35) {
                if (major != 1 || !evaluations->SupportsAccessoryMesh() ||
                    !evaluations->SupportsAccessoryTailCurveWrite() || !evaluations->SupportsBoneMotionBatch())
                    return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_35)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api135(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_34) {
                if (major != 1 || !evaluations->SupportsAccessoryTailCurveWrite() ||
                    !evaluations->SupportsBoneMotionBatch()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_34)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api134(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_33) {
                if (major != 1 || !evaluations->SupportsAccessoryTailCurveWrite() ||
                    !evaluations->SupportsBoneMotionBatch()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_33)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api133(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_32) {
                if (major != 1 || !evaluations->SupportsAccessoryTailCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_32)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api132(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_31) {
                if (major != 1 || !evaluations->SupportsAccessoryTailCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_31)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api131(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_30) {
                if (major != 1 || !evaluations->SupportsPositiveAccessoryCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_30)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api130(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_29) {
                if (major != 1 || !evaluations->SupportsAccessoryCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_29)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api129(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_28) {
                if (major != 1 || !evaluations->SupportsAccessoryMotionWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_28)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api128(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_27) {
                if (major != 1 || !evaluations->SupportsAccessoryMotion()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_27)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api127(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == MMS_EVALUATION_SERVICE_VERSION_1_26) {
                if (major != 1 || !evaluations->SupportsAccessoryMotion()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_26)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api126(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 25) {
                if (major != 1 || !evaluations->SupportsEnvironmentTail()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_25)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api125(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 24) {
                if (major != 1 || !evaluations->SupportsPositiveEnvironmentCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_24)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api124(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 23) {
                if (major != 1 || !evaluations->SupportsEnvironmentCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_23)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api123(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 22) {
                if (major != 1 || !evaluations->SupportsEnvironmentMotionWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_22)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api122(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 21) {
                if (major != 1 || !evaluations->SupportsEnvironmentMotion()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_21)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api121(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 20) {
                if (major != 1 || !evaluations->SupportsSignedScene()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_20)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api120(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 19) {
                if (major != 1 || !evaluations->SupportsCameraTransform()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_19)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api119(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 18) {
                if (major != 1 || !evaluations->SupportsPositiveCameraCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_18)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api118(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 17) {
                if (major != 1 || !evaluations->SupportsCameraCurveWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_17)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api117(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 16) {
                if (major != 1 || !evaluations->SupportsCameraMotionWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_16)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api116(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 15) {
                if (major != 1 || !evaluations->SupportsCameraMotionWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_15)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api115(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 14) {
                if (major != 1 || !evaluations->SupportsCameraMotionWrite()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_14)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api114(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 13) {
                if (major != 1 || !evaluations->SupportsCameraMotion()) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_13)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api113(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 12) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_12)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api112(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 11) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_11)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api111(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 10) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_10)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api110(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 9) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_9)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api19(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 8) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_8)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api18(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 7) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_7)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api17(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 6) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_6)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api16(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 5) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_5)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api15(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 4) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_4)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api14(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 3) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_3)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api13(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 2) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_2)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api12(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            if (minor == 1) {
                if (major != 1) return MMS_E_VERSION;
                if (!out || bytes < sizeof(MmsEvaluationApiV1_1)) return MMS_E_ARGUMENT;
                const auto api = evaluations->Api11(i.evaluation);
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            return Table(major, minor, bytes, out, evaluations->Api(i.evaluation));
        }
        if (id == "mms.scene" && scene) {
            if (!out || bytes < sizeof(MmsSceneApiV1)) return MMS_E_ARGUMENT;
            if (major != 1 || minor > 1) return MMS_E_VERSION;
            if (minor == 1) {
                if (bytes < sizeof(MmsSceneApiV1_1)) return MMS_E_ARGUMENT;
                MmsSceneApiV1_1 api{};
                if (const auto result = scene->Api(i.scene, api)) return result;
                std::memcpy(out, &api, sizeof(api)); return MMS_OK;
            }
            MmsSceneApiV1 api{};
            if (const auto result = scene->Api(i.scene, api)) return result;
            std::memcpy(out, &api, sizeof(api)); return MMS_OK;
        }
        if (id == MMS_SCENE_EDIT_SERVICE && removeSceneAccessory) {
            MmsSceneEditApiV1 api{Header<MmsSceneEditApiV1>(), &i, [](void* context, MmsObjectRef object) {
                return Boundary([&] {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& instance = *static_cast<Instance*>(context);
                    auto& host = *instance.host;
                    return host.SceneEditCall(instance, [&] { return host.removeSceneAccessory(object); });
                });
            }};
            if (importSceneAccessory && (minor == 1 || (removeSceneModel &&
                (minor == 2 || (minor == 3 && importSceneModel))))) {
                constexpr uint32_t sizes[] = {sizeof(MmsSceneEditApiV1), sizeof(MmsSceneEditApiV1_1),
                    sizeof(MmsSceneEditApiV1_2), sizeof(MmsSceneEditApiV1_3)};
                const auto size = sizes[minor];
                if (!out || bytes < size) return MMS_E_ARGUMENT;
                if (major != 1) return MMS_E_VERSION;
                api.h = {size, 1, uint16_t(minor)};
                const MmsSceneEditApiV1_3 sceneEdits{{{api, ImportSceneObject<false>}, [](void* context, MmsObjectRef object) {
                    return Boundary([&] {
                        if (!context) return MMS_E_ARGUMENT;
                        auto& instance = *static_cast<Instance*>(context);
                        auto& host = *instance.host;
                        return host.SceneEditCall(instance, [&] { return host.removeSceneModel(object); });
                    });
                }}, ImportSceneObject<true>};
                std::memcpy(out, &sceneEdits, size);
                return MMS_OK;
            }
            return Table(major, minor, bytes, out, api);
        }
        if (id == "mms.settings" && globalSettings && !i.settingsManifestId.empty()) {
            if (settingsTeardown || closing || i.stopping) return MMS_E_NOT_READY;
            return Table(major, minor, bytes, out, SettingsApi(i));
        }
        if (id == "mms.render.mme.on12") return Table(major, minor, bytes, out, MmeOn12Api());
        if (id == "mms.storage") {
            if (minor != 1) return Table(major, minor, bytes, out, storage.Api(i.storage));
            if (major != 1) return MMS_E_VERSION;
            if (!out || bytes < sizeof(MmsStorageApiV1_1)) return MMS_E_ARGUMENT;
            MmsStorageApiV1_1 api{storage.Api(i.storage), 1, 0};
            api.base.h = {sizeof(api), 1, 1};
            std::memcpy(out, &api, sizeof(api));
            return MMS_OK;
        }
        if (id == "mms.edit" && edits) {
            if (!minor) return Table(major, minor, bytes, out, EditApi(i));
            if (major != 1 || minor > 4 || !evaluations || !evaluations->SupportsMotionWrite() ||
                (minor >= 2 && !evaluations->SupportsMorphMotionWrite()) ||
                (minor >= 3 && !evaluations->SupportsBoneMotionBatch())) return MMS_E_VERSION;
            const size_t sizes[]{0, sizeof(MmsEditApiV1_1), sizeof(MmsEditApiV1_2), sizeof(MmsEditApiV1_3), sizeof(MmsEditApiV1_4)};
            const auto size = sizes[minor];
            if (!out || bytes < size) return MMS_E_ARGUMENT;
            MmsEditApiV1_4 api{};
            auto& prior = api.base;
            prior.base.base.base = EditApi(i);
            prior.base.base.base.h = {uint32_t(size), 1, uint16_t(minor)};
            prior.base.base.stageBoneMotionRange = [](void* context, MmsHandle transaction, MmsHandle source,
                const MmsBoneMotionReplaceV1* request) {
                return Boundary([&] {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& instance = *static_cast<Instance*>(context);
                    return instance.host->StageNativeMotion(instance, transaction, source, request,
                        &EvaluationStore::StageMotion);
                });
            };
            prior.base.stageMorphMotionRange = [](void* context, MmsHandle transaction, MmsHandle source,
                const MmsMorphMotionReplaceV1* request) {
                return Boundary([&] {
                    if (!context) return MMS_E_ARGUMENT;
                    auto& instance = *static_cast<Instance*>(context);
                    return instance.host->StageNativeMotion(instance, transaction, source, request,
                        &EvaluationStore::StageMorphMotion);
                });
            };
            prior.stageBoneMotionBatch = &StageMotionBatch<false>;
            api.stageSignedBoneMotionBatch = &StageMotionBatch<true>;
            std::memcpy(out, &api, size);
            return MMS_OK;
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
        if (dx12Pass == &i) dx12Pass = nullptr;
        if (dx12Preview == &i) dx12Preview = nullptr;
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
        Drain();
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
            auto instance = std::make_unique<Instance>(); auto& i = *instance; i.host = this; i.ui = {&registry, m.id}; i.render.id = m.id; i.status = {m.id, "validated", {}, m.package};
            i.images.owner = &images;
            i.scene.textureImages = images.SceneTextureApi(i.images);
            i.evaluation.owner = evaluations.get();
#if !MMD_ORIGINAL_PROFILE
            if (captureSimulation) {
                i.evaluation.simulation = &simulation;
                i.evaluation.simulationOwner = &i;
            }
#endif
            i.storage.store = &storage; i.storage.id = m.id;
            if (globalSettings && std::find(m.capabilities.begin(), m.capabilities.end(), "settings.global") != m.capabilities.end())
                i.settingsManifestId = m.id;
            i.edit.store = edits.get(); i.edit.id = m.id;
            i.refresh.queue = &registry.Refresh(); i.refresh.owner = m.id;
            for (const auto& dep : m.dependencies) i.dependencies.push_back(dep.id);
            bool ready = std::all_of(i.dependencies.begin(), i.dependencies.end(), [&](const auto& d) { return started.count(d) != 0; });
            if (!ready) { i.status.stage = "failed"; i.status.error = "dependency failed to start"; failed.push_back(i.status); Write(m.id + ": " + i.status.error); if (!m.startupRenderBackend.empty()) RecordMmeStartupError(m.id, i.status.error); continue; }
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
                if (!m.startupRenderBackend.empty()) RecordMmeStartupError(m.id, i.status.error);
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
                                 std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importModel) {
    if (GetCurrentThreadId() != impl_->thread || impl_->loadAttempted || ExecutingCallback())
        throw std::invalid_argument("scene editor configuration boundary");
    impl_->removeSceneAccessory = std::move(removeAccessory);
    impl_->importSceneAccessory = std::move(importAccessory);
    impl_->removeSceneModel = std::move(removeModel);
    impl_->importSceneModel = std::move(importModel);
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
MmsResult Manager::BeginDx12VideoExport(uint64_t generation, uint32_t mode) noexcept {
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
bool Manager::RecordDx9Material(MmsDx9MaterialDrawV1_9& snapshot) noexcept {
    auto& host = *impl_;
    if (host.closing || host.active || GetCurrentThreadId() != host.thread) return false;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx9Record) continue;
        if (client->dx9FrameLifecycle && !client->dx9FrameActive) return false;
        auto& draw = snapshot.flags.colors.depth.authored.shader.outline.draw;
        auto* submitted = &draw;
        MmsDx9MaterialDrawV1_5 legacy;
        if (client->dx9MaterialMinor == MMS_DX9_MATERIAL_MME_COUNTS_SERVICE_MINOR) {
            draw.h = {sizeof(snapshot), 1, MMS_DX9_MATERIAL_MME_COUNTS_MINOR};
        } else if (client->dx9MaterialMinor == MMS_DX9_MATERIAL_MME_FLAGS_SERVICE_MINOR) {
            draw.h = {sizeof(snapshot.flags), 1, MMS_DX9_MATERIAL_MME_FLAGS_MINOR};
        } else if (client->dx9MaterialMinor == MMS_DX9_MATERIAL_MME_COLORS_SERVICE_MINOR) {
            draw.h = {sizeof(snapshot.flags.colors), 1, MMS_DX9_MATERIAL_MME_COLORS_MINOR};
        } else if (draw.mode == MMS_DX9_DRAW_ZPLOT && client->dx9MaterialMinor < MMS_DX9_MATERIAL_ZPLOT_SERVICE_MINOR) {
            if (draw.objects[draw.objectIndex].kind == MMS_OBJECT_ACCESSORY) return false;
            legacy = snapshot.flags.colors.depth.authored;
            auto& base = legacy.shader.outline.draw;
            base.h = {sizeof(legacy), 1, MMS_DX9_MATERIAL_AUTHORED_COLOR_MINOR};
            base.mode = MMS_DX9_DRAW_OBJECT_SS;
            submitted = &base;
        }
        ++host.active;
        const auto result = Boundary([&] { return client->dx9Record(client->dx9User, submitted); });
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
bool Manager::RecordDx9Scene(MmsDx9SceneFrameV1_6& payload, uint32_t phase) noexcept {
    auto& host = *impl_;
    if (host.closing || host.active || GetCurrentThreadId() != host.thread) return false;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx9Record) continue;
        if (!Impl::AcceptsDx9ScenePhase(*client, phase)) return false;
        if (client->dx9FrameLifecycle && phase != MMS_DX9_SCENE_CAPTURE_FRAME && !client->dx9FrameActive)
            return false;
        auto& frame = payload.effect.lifecycle.timing.frame;
        if (client->dx9FrameLifecycle && client->dx9EffectInputs) {
            frame.h = client->dx9SceneMaterialNames ?
                MmsHeader{sizeof(payload), 1, MMS_DX9_SCENE_MATERIAL_NAMES_MINOR} :
                MmsHeader{sizeof(payload.effect), 1, MMS_DX9_SCENE_EFFECT_INPUTS_MINOR};
        }
        client->dx9SceneDispatching = true;
        ++host.active;
        const auto result = Boundary([&] { return client->dx9Scene(client->dx9SceneUser, &frame, phase); });
        --host.active;
        client->dx9SceneDispatching = false;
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
void Manager::RetireDx12Viewport(uint64_t generation) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || ExecutingCallback()) return;
    for (auto* client : {host.dx12Pass, host.dx12Preview}) {
        if (!client || client->stopping || !client->started) continue;
        ++host.active;
        Boundary([&] { client->dx12Retire(client->dx12User, generation); return MMS_OK; });
        --host.active;
    }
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
MmsResult Manager::RecordDx12Postprocess(MmsDx12PostprocessFrameV1_1 frame,
                                        const Dx12PostprocessCommandSink& sink) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
    if (InCallback() || host.closing) return MMS_E_NOT_READY;
    const bool exporting = frame.exportMode != 0;
    const auto& session = host.dx12Video;
    if (exporting && (session.mode != frame.exportMode || session.generation != frame.base.deviceGeneration))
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
        frame.base.commands = sink.begin(sink.context);
        if (!frame.base.commands) { status = MMS_E_FAILED; break; }
        const bool extended = client->dx12PostprocessMinor >= MMS_DX12_POSTPROCESS_EXPORT_MINOR;
        frame.base.h = extended ? MmsHeader{sizeof(frame), 1, MMS_DX12_POSTPROCESS_EXPORT_MINOR} :
            MmsHeader{sizeof(frame.base), 1, 0};
        client->dx12PostprocessGeneration = frame.base.deviceGeneration;
        const auto result = Boundary([&] { return client->dx12Postprocess(client->dx12PostprocessUser, &frame.base); });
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
bool Manager::HasDx12MaterialSelectors(std::uint32_t minimumMinor) const noexcept {
    const auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return false;
    for (const auto& client : host.instances)
        if (client->started && !client->stopping && client->dx12MaterialSelect &&
            client->dx12MaterialMinor >= minimumMinor) return true;
    return false;
}
ID3D12PipelineState* Manager::SelectDx12Material(const MmsDx12MaterialDrawV1& draw,
                                                bool* programReady, std::uint32_t mode) noexcept {
    auto& host = *impl_;
    if (GetCurrentThreadId() != host.thread || host.closing || InCallback()) return nullptr;
    for (const auto& client : host.instances) {
        if (!client->started || client->stopping || !client->dx12MaterialSelect ||
            (mode == MMS_DX12_GEOMETRY_EDGE && !client->dx12MaterialMinor) ||
            (mode == MMS_DX12_GEOMETRY_SHADOW && client->dx12MaterialMinor < MMS_DX12_MATERIAL_DRAW_STATE_MINOR) ||
            (mode == MMS_DX12_GEOMETRY_ZPLOT && client->dx12MaterialMinor < MMS_DX12_MATERIAL_ZPLOT_MINOR) ||
            ((draw.material.flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY) &&
             client->dx12MaterialMinor < MMS_DX12_MATERIAL_SCRIPT_MINOR)) continue;
        if (programReady) *programReady = false;
        auto legacy = draw;
        MmsDx12MaterialDrawV1_1 program{};
        MmsDx12MaterialDrawV1_2 script{};
        MmsDx12MaterialDrawV1_3 uniforms{};
        MmsDx12MaterialDrawV1_4 drawState{};
        MmsDx12MaterialDrawV1_6 gpu{};
        MmsDx12MaterialDrawV1_7 modulation{};
        MmsDx12MaterialDrawV1_8 edge{};
        MmsDx12MaterialDrawV1_9 ground{};
        MmsDx12MaterialDrawV1_10 mmeColors{};
        MmsDx12MaterialDrawV1_11 mmeCounts{};
        MmsDx12MaterialDrawV1_12 mmeModulation{};
        const auto* request = &draw;
        if (draw.h.minor > client->dx12MaterialMinor) {
            if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_MME_MODULATION_MINOR && draw.h.size >= sizeof(mmeModulation)) {
                mmeModulation = reinterpret_cast<const MmsDx12MaterialDrawV1_12&>(draw);
                auto& base = mmeModulation.counts.colors.ground.outline.material.geometry.drawState.uniforms.script.program.base;
                base.h = {sizeof(mmeModulation), 1, MMS_DX12_MATERIAL_MME_MODULATION_MINOR};
                request = &base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_MME_COUNTS_MINOR && draw.h.size >= sizeof(mmeCounts)) {
                mmeCounts = reinterpret_cast<const MmsDx12MaterialDrawV1_11&>(draw);
                auto& base = mmeCounts.colors.ground.outline.material.geometry.drawState.uniforms.script.program.base;
                base.h = {sizeof(mmeCounts), 1, MMS_DX12_MATERIAL_MME_COUNTS_MINOR};
                request = &base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_MME_COLORS_MINOR && draw.h.size >= sizeof(mmeColors)) {
                mmeColors = reinterpret_cast<const MmsDx12MaterialDrawV1_10&>(draw);
                auto& base = mmeColors.ground.outline.material.geometry.drawState.uniforms.script.program.base;
                base.h = {sizeof(mmeColors), 1, MMS_DX12_MATERIAL_MME_COLORS_MINOR};
                request = &base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_GROUND_SHADOW_COLOR_MINOR && draw.h.size >= sizeof(ground)) {
                ground = reinterpret_cast<const MmsDx12MaterialDrawV1_9&>(draw);
                auto& base = ground.outline.material.geometry.drawState.uniforms.script.program.base;
                base.h = {sizeof(ground), 1, MMS_DX12_MATERIAL_GROUND_SHADOW_COLOR_MINOR};
                request = &base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_EDGE_COLOR_MINOR && draw.h.size >= sizeof(edge)) {
                edge = reinterpret_cast<const MmsDx12MaterialDrawV1_8&>(draw);
                auto& base = edge.material.geometry.drawState.uniforms.script.program.base;
                base.h = {sizeof(edge), 1, MMS_DX12_MATERIAL_EDGE_COLOR_MINOR};
                request = &base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_TEXTURE_MODULATION_MINOR && draw.h.size >= sizeof(modulation)) {
                modulation = reinterpret_cast<const MmsDx12MaterialDrawV1_7&>(draw);
                modulation.geometry.drawState.uniforms.script.program.base.h = {sizeof(modulation), 1, MMS_DX12_MATERIAL_TEXTURE_MODULATION_MINOR};
                request = &modulation.geometry.drawState.uniforms.script.program.base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_GPU_UNIFORMS_MINOR && draw.h.size >= sizeof(gpu)) {
                gpu = reinterpret_cast<const MmsDx12MaterialDrawV1_6&>(draw);
                gpu.drawState.uniforms.script.program.base.h = {sizeof(gpu), 1, MMS_DX12_MATERIAL_GPU_UNIFORMS_MINOR};
                request = &gpu.drawState.uniforms.script.program.base;
            } else if (mode == MMS_DX12_GEOMETRY_SHADOW && client->dx12MaterialMinor >= MMS_DX12_MATERIAL_DRAW_STATE_MINOR &&
                draw.h.size >= sizeof(drawState)) {
                drawState = reinterpret_cast<const MmsDx12MaterialDrawV1_4&>(draw);
                drawState.uniforms.script.program.base.h = {sizeof(drawState), 1, MMS_DX12_MATERIAL_DRAW_STATE_MINOR};
                request = &drawState.uniforms.script.program.base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_UNIFORMS_MINOR && draw.h.size >= sizeof(uniforms)) {
                uniforms = reinterpret_cast<const MmsDx12MaterialDrawV1_3&>(draw);
                uniforms.script.program.base.h = {sizeof(uniforms), 1, MMS_DX12_MATERIAL_UNIFORMS_MINOR};
                request = &uniforms.script.program.base;
            } else if (client->dx12MaterialMinor >= MMS_DX12_MATERIAL_SCRIPT_MINOR && draw.h.size >= sizeof(script)) {
                script = reinterpret_cast<const MmsDx12MaterialDrawV1_2&>(draw);
                script.program.base.h = {sizeof(script), 1, MMS_DX12_MATERIAL_SCRIPT_MINOR};
                request = &script.program.base;
            } else if (client->dx12MaterialMinor && draw.h.size >= sizeof(program)) {
                program = reinterpret_cast<const MmsDx12MaterialDrawV1_1&>(draw);
                program.base.h = {sizeof(program), 1, MMS_DX12_MATERIAL_PROGRAM_MINOR};
                request = &program.base;
            } else {
                legacy.h = {sizeof(legacy), 1, 0};
                request = &legacy;
            }
        }
        Microsoft::WRL::ComPtr<ID3D12PipelineState> replacement;
        host.selectingDx12Material = true;
        ++host.active;
        const auto result = Boundary([&] {
            return client->dx12MaterialSelect(client->dx12MaterialUser, request, replacement.GetAddressOf());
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
