#pragma once
#include <mms/dx9_material.h>
#include <mms/dx9_export_context.h>
#include <mms/dx9_validation_context.h>
#include <mms/project_effects.h>
#include <mms/compute_deformer.h>
#include <mms/pose.h>
#include "ui_registry.hpp"
#include "loader_win32.hpp"
#include "render_service.hpp"
#include "scene_store.hpp"
#include "scene_edit_source.hpp"
#include "storage_store.hpp"
#include <list>

struct MmsDx12ViewportFrameV1;
struct MmsDx12VideoSampleInfoV1;
struct MmsDx12EffectClocksV1;
struct MmsDx12SceneTargetsV1;
struct MmsDx12SceneObjectV1;
struct MmsDx12MaterialDrawV1;
struct MmsDx12PostprocessFrameV1;
struct MmsDx12FrameLayerV1;
struct MmsDx12FrameLayerListV1;
struct ID3D12PipelineState;

namespace mikumikustudio::physics_simulation { struct ProjectCapture; }
namespace mikumikustudio { struct SamplerDefaults; }
namespace mikumikustudio::plugins {
struct Dx12SceneTargetSink;
struct Dx12PostprocessCommandSink;
// UI-thread-only notification staging. A reservation allocates before the
// associated edit commits; publishing it never allocates or drops an item.
class PropertyNotificationQueue {
public:
    using Item = std::pair<std::string, uint64_t>;
    class Reservation {
        friend class PropertyNotificationQueue;
        PropertyNotificationQueue* owner_ = nullptr;
        std::list<Item> staged_;
    public:
        Reservation() = default;
        Reservation(const Reservation&) = delete;
        Reservation& operator=(const Reservation&) = delete;
        ~Reservation() { if (owner_) --owner_->reserved_; }
    };
    MmsResult Prepare(const std::string& id, Reservation& out) {
        if (out.owner_ || id.empty()) return MMS_E_ARGUMENT;
        if (pending_.size() + reserved_ >= 64) return MMS_E_BUSY;
        out.staged_.emplace_back(id, 0);
        out.owner_ = this; ++reserved_;
        return MMS_OK;
    }
    void Publish(Reservation& item, uint64_t revision) noexcept {
        if (item.owner_ != this) return;
        item.staged_.front().second = revision;
        pending_.splice(pending_.end(), item.staged_);
        item.owner_ = nullptr; --reserved_;
    }
    bool Empty() const noexcept { return pending_.empty(); }
    const Item& Front() const noexcept { return pending_.front(); }
    void Pop() noexcept { pending_.pop_front(); }
private:
    std::list<Item> pending_;
    size_t reserved_ = 0;
};
class EditHost;
class EvaluationStore;
struct PluginStatus { std::string id, stage, error; fs::path package; };
class Manager {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    Manager(fs::path userRoot, Log log, std::function<void()> uiChanged = {}, bool forceFallback = false,
        std::shared_ptr<SceneStore> scene = {}, bool unifiedSettings = false,
        std::shared_ptr<EvaluationStore> evaluations = {}, fs::path globalSettingsPath = {});
    ~Manager();
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;
    void Load(const fs::path& pluginsRoot);
    // Trusted host integration for an already loaded native plugin. Retains
    // this exact module and uses the normal client, callbacks and retirement;
    // no discovery, manifest, dependency loading or alternate DLL copy occurs.
    // Call on the UI thread outside callbacks, including after ordinary Load.
    enum class MemberAccess { None, Read, ReadWithLocalPose };
    MmsResult AttachInternalPlugin(HMODULE module, const std::string& id,
                                   MemberAccess = MemberAccess::None,
                                   const std::vector<std::string>& capabilities = {}) noexcept;
    // Explicit opt-in before the first Load. The external host must outlive
    // this manager or a completed DetachEditHost; no service is enabled by
    // the ordinary constructor. Cached plugin tables remain safe after detach.
    MmsResult AttachEditHost(EditHost&) noexcept;
    // UI-thread lifecycle boundary, never from a callback. Cancels pending
    // edits before disconnecting. Any failure leaves the host attached. A
    // failing cancellation still releases all tokens and poisons the host;
    // a later safe retry can disconnect the now-empty store.
    MmsResult DetachEditHost() noexcept;
    // UI-thread configuration outside callbacks. Runs after a successful edit
    // commit/undo/redo has released its publication gate. A throwing observer
    // is logged; it cannot roll back the already committed journal.
    void SetEditPublished(std::function<void()>);
    // Owner thread. A reader finishes all validation and fallible work before
    // copying to caller storage. Neither provider retains argument pointers.
    using LocalPoseRead = std::function<MmsResult(MmsLocalPoseViewV1&, MmsLocalBonePoseV1*,
                                                 uint32_t, uint32_t, MmsId*)>;
    using LocalPoseApply = std::function<MmsResult(const MmsLocalPoseViewV1&, const MmsLocalBoneEditV1*, uint32_t)>;
    using BoneKeyRead = std::function<MmsResult(MmsBoneKeySetV1&, MmsRegisteredBoneKeyV1*, uint32_t)>;
    using LocalMorphRead = std::function<MmsResult(MmsLocalMorphViewV1&, float*, uint32_t)>;
    using PoseBatchApply = std::function<MmsResult(const MmsPoseBatchV1&, const std::shared_ptr<SceneEditSourceProof>&)>;
    using BoneKeysApply = std::function<MmsResult(const MmsBoneKeyBatchV1&, const std::shared_ptr<SceneEditSourceProof>&)>;
    using MorphKeyRead = std::function<MmsResult(MmsMorphKeySetV1&, MmsRegisteredMorphKeyV1*, uint32_t)>;
    using MorphKeysApply = std::function<MmsResult(const MmsMorphKeyBatchV1&, const std::shared_ptr<SceneEditSourceProof>&)>;
    using TrackStateRead = std::function<MmsResult(MmsPoseTrackViewV1&, MmsPoseTrackStateV1*, uint32_t)>;
    using DisplayKeyRead = std::function<MmsResult(MmsDisplayKeySetV1&, MmsRegisteredDisplayKeyV1*, uint32_t,
        uint8_t*, uint32_t, MmsDisplayParentV1*, uint32_t)>;
    using DisplayKeysApply = std::function<MmsResult(const MmsDisplayKeyBatchV1&, const std::shared_ptr<SceneEditSourceProof>&)>;
    using DisplayKeysPreview = std::function<MmsResult(const MmsDisplayKeyModelEditV1&, MmsDisplayKeyPreviewV1&,
        uint8_t*, uint32_t, MmsDisplayParentStateV1*, uint32_t)>;
    void SetLocalPoseAccess(LocalPoseRead, LocalPoseApply, BoneKeyRead, LocalMorphRead, PoseBatchApply,
                            BoneKeysApply, MorphKeyRead, MorphKeysApply, TrackStateRead, DisplayKeyRead, DisplayKeysApply,
                            DisplayKeysPreview);
    void SetSceneObjectEdit(std::function<MmsResult(MmsObjectRef)> removeAccessory,
                            std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importAccessory,
                            std::function<MmsResult(MmsObjectRef)> removeModel,
                            std::function<MmsResult(const wchar_t*, MmsObjectRef&)> importModel,
                            std::function<MmsResult(const MmsAccessoryAttachmentEditV1&)> setAccessoryAttachment = {},
                            std::function<MmsResult(const MmsAccessoryAttachmentBatchEditV1&,
                                const std::shared_ptr<SceneEditSourceProof>&)> setAccessoryAttachments = {});
    // Trusted owner-thread host scope. It neither enters a plugin command nor
    // changes EditOrigin. Only one scope may exist; its borrowed handle is
    // never reused. Throws for invalid ownership/lifecycle or an active scope.
    std::unique_ptr<ScopedHostSceneEditSource> EnterHostSceneEditSource(std::shared_ptr<SceneEditSourceProof>);
    // True only while an approved edit call enters the attached host. Keep
    // InCallback() checks for scene/project operations; this narrowly permits
    // the edit gate, not arbitrary work from a plugin callback.
    bool CanInvokeEdit() const noexcept;
    bool CanPlanTimelineDraft() const noexcept;
    void Drain();
    // UI-thread safe boundary; false leaves pending notifications for retry.
    bool FlushPropertyNotifications() noexcept;
    // Pure host invalidation uses the same safe dispatch boundary, without
    // entering the plugin task/edit origin or refreshing the complete UI.
    void SetRefreshGuard(std::function<bool()>);
#if !MMD_ORIGINAL_PROFILE
    void SetPhysicsProjectCapture(std::function<MmsResult(uint32_t, uint32_t,
        physics_simulation::ProjectCapture&)>);
#endif
    void AdvanceRefreshEpoch();
    // Trusted SharedHistory publication signal. Records a scalar revision and
    // posts the existing refresh dispatcher; never reads plugins or edits UI.
    void NotifyHistoryPublication(uint64_t) noexcept;
    void NotifyTimelineSelection() noexcept;
    // A name-column change needs no rescan of keyframe pools.
    void NotifyModelSelection() noexcept;
    void NotifyRowSelection() noexcept;
    void RetryTimelineSelectionWake() noexcept;
    // Internal host-integration device notifications; not part of the C ABI.
    // RecordDevice* are UI-thread scalar updates: no dispatch, no allocation. A
    // rejected generation changes nothing. Repeated loss state with the same
    // generation is ignored, so a burst of loss/restore keeps only the latest
    // loss and the current availability. FlushDeviceEvents dispatches at the
    // same safe boundary as Event and additionally requires Render to have no
    // lease drain pending. False leaves the batch pending for a retry; a device
    // state change between callbacks abandons the stale remainder.
    void RecordDeviceLost(uint64_t) noexcept;
    void RecordDeviceRestored(uint64_t) noexcept;
    bool DeviceEventsPending() const noexcept;
    bool FlushDeviceEvents() noexcept;
    bool Stop();
    void Event(uint32_t kind, MmsBytes payload = {}, uint32_t version = 0,
               MmsObjectRef object = {});
    UiRegistry& Ui();
    // UI thread. Check declarative keymap entries without invoking a plugin.
    std::string ShortcutConflict(uint32_t key, uint32_t modifiers, bool viewport) const;
    MmsResult SaveUiPreferences();
    StorageStore& Storage();
    bool CanRefreshRecovery() noexcept;
    uint64_t ProjectEffectsProvider() const noexcept;
    MmsResult InvokeProjectEffects(uint64_t provider,
        const std::function<MmsResult(const MmsProjectEffectsProviderV1&)>&) noexcept;
    RenderService& Render();
    bool HasDx12ViewportPass() const noexcept;
    bool IsDx12PathTracingPreview(bool video) const noexcept;
    bool HasDx12FramePrepare(bool video) const noexcept;
    bool HasDx12VideoExportPass(uint32_t mode) const noexcept;
    MmsResult BeginDx12VideoExport(uint64_t generation, uint32_t mode, uint64_t previewGeneration = 0) noexcept;
    void EndDx12VideoExport(uint64_t generation) noexcept;
    void ReadDx12Carriers(const wchar_t* project, const MmsDx12SceneObjectV1*, std::uint32_t, std::uint8_t*) noexcept;
    void SetDx12ViewportProjectChanged(std::function<bool(bool)> callback);
    // The application's device snapshot outlives this manager and is updated on its UI thread.
    void SetSamplerSnapshot(const SamplerDefaults*) noexcept;
    // Host UI-thread provider of the current actual D3D9 load/device state.
    MmsResult SetDx9ValidationContext(std::function<MmsResult(MmsDx9ValidationContextV1&)>);
    void SetViewportBackendControl(std::function<MmsResult(bool)> callback);
    bool HasDx9MaterialRecorder() const noexcept;
    bool RecordDx9Material(MmsDx9MaterialDrawV1&) noexcept;
    bool RecordDx9Background(const MmsDx9BackgroundDrawV1&) noexcept;
    bool RecordDx9Clear(const MmsDx9ClearV1&) noexcept;
    bool HasDx9SceneRecorder(uint32_t phase) const noexcept;
    bool RecordDx9Scene(MmsDx9SceneFrameV1&, uint32_t phase, const MmsDx9ExportContextV1&) noexcept;
    bool HandleDx12EditorMessage(MSG* message) noexcept;
    MmsResult RecordDx12ViewportPass(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
        const MmsSpan&, const MmsSpan& materialShadows, const MmsDx12SceneTargetsV1&,
        const MmsSpan& postprocessImages, const MmsDx12VideoSampleInfoV1*) noexcept;
    MmsResult RecordDx12ViewportPreprocess(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
        const Dx12SceneTargetSink*, const MmsDx12VideoSampleInfoV1*) noexcept;
    MmsResult PrepareDx12ViewportFrame(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
        const Dx12SceneTargetSink*, const MmsDx12VideoSampleInfoV1*) noexcept;
    bool HasDx12LayerProducers() const noexcept;
    MmsResult RecordDx12LayerProducers(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
        const MmsSpan& styles, const MmsSpan& materialShadows, const MmsDx12VideoSampleInfoV1*,
        std::uint64_t radianceRevision, const Dx12PostprocessCommandSink&) noexcept;
    void ClearDx12FrameLayers() noexcept;
    MmsResult QueryDx12FrameLayer(const char* name, MmsDx12FrameLayerV1& out) const noexcept;
    MmsResult QueryDx12FrameLayers(MmsDx12FrameLayerListV1& out) const noexcept;
    void RetireDx12Viewport(uint64_t) noexcept;
    bool HasGpuDx12Deformers(uint32_t stage) const noexcept;
    MmsResult EvaluateGpuDx12Deformers(uint32_t stage, const MmsDx12DeformerFrameV1&) noexcept;
    bool HasDx12Postprocess(uint32_t exportMode) const noexcept;
    MmsResult RecordDx12Postprocess(MmsDx12PostprocessFrameV1, const Dx12PostprocessCommandSink&) noexcept;
    void RetireDx12Postprocess(uint64_t) noexcept;
    void SetDx12MaterialRedraw(std::function<bool()> callback);
    struct CacheHost {
        std::function<uint32_t()> queryFlags;
        std::function<std::filesystem::path()> root;
        std::function<void(const std::filesystem::path&)> touch;
    };
    void SetCacheHost(CacheHost host);
    bool HasDx12MaterialSelectors(std::uint32_t minimumMinor = 0) const noexcept;
    bool SelectingDxfxMaterial() const noexcept;
    ID3D12PipelineState* SelectDx12Material(const MmsDx12MaterialDrawV1&, bool* programReady, std::uint32_t mode) noexcept;
    bool InCallback() const;
    // Excludes an idle prepared project load, which shutdown must cancel.
    bool ExecutingCallback() const;
    std::vector<PluginStatus> Status() const;
};
}
