#include "legacy_scene_session.hpp"
#include "legacy_dispatch_audit.hpp"
#include "native_pose_scope.hpp"
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "legacy_native_client.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "parent_admission_probe.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include <algorithm>
#include <array>
#include "legacy_pose_projection.hpp"
#include "legacy_bone_key_projection.hpp"
#include "legacy_display_key_projection.hpp"
#include "legacy_nav_writeback.hpp"
#include "native_floor_history.hpp"
#include "native_global_commands.hpp"
#include "native_physics_mode.hpp"
#include <optional>

namespace mikumikustudio::plugins {
namespace {
struct PublicationPermit { bool allowed = true; };
// Retirement can be requested by the journal's admission gate itself. Check
// the callback permit inside the final prepared candidate, after that gate,
// instead of relying only on a check before CommitNative. Once published,
// undo/redo must remain available after the originating plugin is unloaded.
struct GuardedChange final : HistoryChange, std::enable_shared_from_this<GuardedChange> {
    std::shared_ptr<HistoryChange> inner;
    std::weak_ptr<PublicationPermit> permit;
    bool published = false;
    GuardedChange(std::shared_ptr<HistoryChange> c, const std::shared_ptr<PublicationPermit>& p)
        : inner(std::move(c)), permit(p) {}
    bool MatchesCurrentTimeline() const noexcept override { return inner->MatchesCurrentTimeline(); }
    uint64_t OwnBytes() const noexcept { return sizeof(*this) + sizeof(PublicationPermit) + 8 * sizeof(void*); }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<GuardedChange> owner;
        std::shared_ptr<PublicationPermit> permit;
        std::unique_ptr<PreparedHistoryChange> inner;
        uint64_t bytes = 0;
        bool IsCurrent() const noexcept override {
            return (owner->published || (permit && permit->allowed)) && inner && inner->IsCurrent();
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            inner->Publish(); owner->published = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareGuarded(out, [&](auto& candidate) { return inner->Prepare(forward, candidate); });
    }
    MmsResult PrepareInitial(SharedHistory& history, bool record, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareGuarded(out, [&](auto& candidate) { return inner->PrepareInitial(history, record, candidate); });
    }
    template<class PrepareCandidate>
    MmsResult PrepareGuarded(std::unique_ptr<PreparedHistoryChange>& out, PrepareCandidate prepare) {
        out.reset(); return Boundary([&]() -> MmsResult {
            auto next = std::make_unique<Candidate>(); next->owner = shared_from_this();
            if (!published) { next->permit = permit.lock(); if (!next->permit || !next->permit->allowed) return MMS_E_STALE; }
            if (auto result = prepare(next->inner)) return result;
            if (!next->inner) return MMS_E_NOT_READY;
            uint64_t bytes = inner->RetainedBytes(); next->inner->TargetRetainedBytes(bytes);
            if (bytes > UINT64_MAX - OwnBytes()) return MMS_E_MEMORY;
            next->bytes = bytes + OwnBytes();
            if (!next->IsCurrent()) return MMS_E_STALE;
            out = std::move(next); return MMS_OK;
        });
    }
    uint64_t RetainedBytes() const noexcept override {
        const auto bytes = inner->RetainedBytes(); return bytes > UINT64_MAX - OwnBytes() ? UINT64_MAX : bytes + OwnBytes();
    }
    bool RequiresPhysicsReset() const noexcept override { return inner->RequiresPhysicsReset(); }
    HistoryEffects Effects() const noexcept override { return inner->Effects(); }
};
std::unique_ptr<LegacySceneMemory> CaptureScene(MMDApp& app, bool accessoryMeshes, LegacyMmdLayout layout,
                                                bool captureParentIds = false) try {
    LegacyMemoryCapacities caps;
    caps.readRateState = ReadFacadeCurveRateState;
    caps.readPointerState = ReadFacadePointerState;
    caps.readModelMarks = ReadFacadeModelMarks;
    caps.readBoneEdits = ReadFacadeBoneEdits;
    caps.readLocalBones = ReadFacadeLocalBones;
    if (captureParentIds) caps.readLocalBonesWithIds = ReadFacadeLocalBonesWithIds;
    caps.readBoneKeys = ReadFacadeBoneKeys;
    caps.readMorphKeys = ReadFacadeMorphKeys;
    caps.readTrackStates = ReadFacadeTrackStates;
    caps.readDisplayKeys = ReadFacadeDisplayKeys;
    caps.readLocalMorphs = ReadFacadeLocalMorphs;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (const auto* model = mdl::Mdl(app.ModelSlot(i)))
            caps.models[i].object = SceneObjectIdentity(model);
        caps.accessories[i] = mdl::KeyPoolCapacity(app.AccessoryKeyTracks()[i]);
    }
    caps.camera = mdl::KeyPoolCapacity(app.CameraKeys());
    caps.light = mdl::KeyPoolCapacity(static_cast<mdl::LightKey*>(app.state.lightKeyTrack));
    caps.lightIdentity = mdl::KeyPoolIdentity(app.LightKeys());
    caps.shadow = mdl::KeyPoolCapacity(static_cast<mdl::SelfShadowKey*>(app.state.selfShadowKeyTrack));
    caps.gravity = mdl::KeyPoolCapacity(static_cast<mdl::GravityKey*>(app.state.gravityKeyTrack));
    caps.clipboard.bonePose = app.BoneCopyRecords();
    caps.clipboard.bones = app.BoneClipboard();
    caps.clipboard.morphs = app.MorphClipboard();
    caps.clipboard.displays = app.DisplayClipboard();
    caps.clipboard.cameras = app.CameraClipboard();
    caps.clipboard.lights = app.LightClipboard();
    caps.clipboard.shadows = app.ShadowClipboard();
    caps.clipboard.gravity = app.GravityClipboard();
    caps.clipboard.accessories = app.AccessoryClipboard();
    caps.mirrors.mainModule = static_cast<HINSTANCE>(app.HInstance());
    caps.mirrors.aviOutputPath = app.AviOutputPath();
    caps.mirrors.captureSavePath = app.CaptureSavePath();
    caps.mirrors.pathWorkspace = &app.PathWorkspace();
    caps.mirrors.lightViewProjection = &app.LightViewProjection();
    caps.mirrors.worldViewProjection = &app.WorldViewProjection();
    caps.mirrors.savedPlacement = &app.SavedPlacement();
    caps.mirrors.viewRotationTransform = &app.ViewRotationTransform();
    caps.mirrors.timelineRange[0] = app.TimelineRangeFirstOffset();
    caps.mirrors.timelineRange[1] = app.TimelineRangeFirstBase();
    caps.mirrors.timelineRange[2] = app.TimelineRangeLastOffset();
    caps.mirrors.timelineRange[3] = app.TimelineRangeLastBase();
    caps.mirrors.accessoryApplyGate = app.AccessoryApplyGate();
    caps.mirrors.frameRangeStartFrame = app.FrameRangeStartFrame();
    caps.mirrors.morphFrameShift = app.MorphFrameShift();
    caps.mirrors.blinkStartFrame = app.BlinkStartFrame();
    caps.mirrors.blinkEndFrame = app.BlinkEndFrame();
    for (int i = 0; i < 7; ++i) caps.mirrors.rotationDialogTemp[i] = app.RotationDialogTemp(i);
    for (int i = 0; i < 3; ++i) caps.mirrors.modelEdgeComboCursor[i] = app.ModelEdgeComboCursor(i);
    caps.mirrors.aviCodecSelection = app.AviCodecSelection();
    return std::make_unique<LegacySceneMemory>(app.state, caps, app.SceneGeneration(), app.SceneRevision(), true,
        &app.SceneLight(), accessoryMeshes, ProjectFacadeEditorFlags, layout, FacadeTimelineReader());
} catch (const std::exception& error) {
    runtime_log::Write("LEGACY_MMD scene capture failed: %s", error.what());
    runtime_log::Trace("LEGACY_MMD scene capture failed: %s", error.what());
    throw;
}
}
struct LegacySceneSession::Impl {
    enum class Phase { Idle, Callback, Refreshing, Finishing, Closed };
    MMDApp& app;
    SharedHistory* history;
    const bool ordinary;
    const DWORD thread = GetCurrentThreadId();
    Capture capture;
    std::shared_ptr<LegacySceneMemoryView> view;
    std::unique_ptr<ScopedSceneCloseDeferral> close;
    std::shared_ptr<PublicationPermit> permit;
    std::unique_ptr<ScopedHostSceneEditSource> parentSource;
    std::shared_ptr<const LegacySceneMemoryEdits> parentEdits;
    MmsHandle parentProjection = 0;
    bool parentCaptureAttempted = false;
    MmsResult parentCaptureResult = MMS_E_NOT_READY;
    struct ParentSourceProof final : SceneEditSourceProof {
        Impl* const owner;
        const DWORD thread = GetCurrentThreadId();
        std::weak_ptr<PublicationPermit> permit;
        ParentSourceProof(Impl& value, const std::shared_ptr<PublicationPermit>& token)
            : owner(&value), permit(token) {}
        MmsResult Query(MmsSceneEditSourceV1&) const noexcept override;
        MmsResult QueryCurrent(MmsSceneEditSourceV1&) const noexcept;
        uint64_t RetainedBytes() const noexcept override {
#if defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION == 143 && _MSVC_STL_UPDATE == 202503L
            return sizeof(std::_Ref_count_obj2<ParentSourceProof>) + sizeof(std::_Ref_count_obj2<PublicationPermit>);
#else
            return UINT64_MAX;
#endif
        }
    };
    Phase phase = Phase::Idle;
    unsigned depth = 0;
    bool retiring = false, retryRefresh = false, captured = false, writable = false, reentered = false;
    MmsResult failure = MMS_OK;
    SharedHistory::NativeIntent intent = SharedHistory::NativeIntent::Adjustment;
    uint64_t binding = 0, journalRevision = 0, journalEpoch = 0, scene = 0, revision = 0;
    int frame = 0;
    bool cameraMode = false;
    LegacyCameraInput input;
    const LegacyMmdLayout layout;
    MouseAction mouseAction = MouseAction::Press;
    struct Drag {
        LegacyCameraInput pose;
        uint64_t scene, revision, binding, epoch, journal;
        int frame;
        bool SameSource(const Impl& s) const noexcept {
            return s.app.SceneGeneration() == scene && s.app.SceneRevision() == revision &&
                s.app.CurrentFrame() == frame && BoundNativePoseGeneration(&s.app) == binding && pose.Current(s.app);
        }
    };
    std::optional<Drag> drag;
    bool InputReady() const noexcept {
        return Thread() && ordinary && history && phase == Phase::Callback && depth == 1 &&
            !writable && !captured && view && view->Root() && !input.active;
    }
    bool InputJournal() noexcept {
        binding = BoundNativePoseGeneration(&app);
        journalEpoch = history->NativeEpoch();
        return !retiring && !retryRefresh && !history->CheckNativeNavigation() && !history->Revision(journalRevision);
    }
    void RollbackDrag() noexcept {
        if (!drag) return;
        if (drag->SameSource(*this)) {
            drag->pose.Rollback(app);
            updates::RequestViewport(&app);
        }
        drag.reset();
    }
    Impl(MMDApp& a, SharedHistory* h, Capture c, bool normal = false, LegacyMmdLayout selected = {})
        : app(a), history(h), ordinary(normal), capture(std::move(c)), layout(selected) {
        if (!capture) capture = [this, meshes = h && !normal] {
            return CaptureScene(app, meshes, layout, ordinary && writable && !cameraMode && !captured && parentSource);
        };
    }
    ~Impl() {
        RollbackDrag();
        if (permit) permit->allowed = false;
        ClearParentProjection();
    }
    void ClearParentProjection() noexcept {
        if (parentProjection) {
            CancelFacadeAccessoryParents(parentProjection);
            ReleaseFacadeAccessoryParents(parentProjection);
        }
        parentProjection = 0;
        parentCaptureAttempted = false;
        parentCaptureResult = MMS_E_NOT_READY;
        parentEdits.reset();
        parentSource.reset();
    }
    void CaptureParentProjection() noexcept {
        if (!ordinary || !writable || parentCaptureAttempted || !view || !view->Root()) return;
        parentCaptureAttempted = true;
        if (!parentSource) return;
        parentCaptureResult = Boundary([&]() -> MmsResult {
            const auto& root = *static_cast<const MMDAppState*>(view->Root());
            std::array<facade_native::ParentProjectionModel, 255> models{};
            std::array<facade_native::ParentProjectionAccessory, 255> accessories{};
            uint32_t modelCount = 0, accessoryCount = 0;
            for (unsigned slot = 0; slot < 255; ++slot) {
                if (root.modelSlots[slot]) models[modelCount++] = {int32_t(slot), 0};
                if (root.objectSlots[slot]) accessories[accessoryCount++] = {int32_t(slot), 0,
                    {root.objectSlots[slot], sizeof(mdl::AccessoryRecord)}};
            }
            const facade_native::ParentProjectionInput input{{sizeof(input), 1, 0}, modelCount, accessoryCount,
                models.data(), accessories.data()};
            return CaptureFacadeAccessoryParents(input, parentProjection);
        });
    }
    bool Thread() const noexcept { return thread == GetCurrentThreadId(); }
    bool Readable() const noexcept { return !app.SceneMutationInProgress() && !app.sceneRecoveryPending && !bake::UiLocked(); }
    bool Bound() const noexcept { return !history || (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == history; }
    bool InitialCurrent() const noexcept {
        uint64_t current = 0;
        return app.SceneGeneration() == scene && app.SceneRevision() == revision && app.CurrentFrame() == frame &&
            (!writable || ((!ordinary || (app.CameraMode() != 0) == cameraMode) &&
                Bound() && BoundNativePoseGeneration(&app) == binding && history->NativeEpoch() == journalEpoch &&
                history->Revision(current) == MMS_OK && current == journalRevision));
    }
    MmsResult Refresh() noexcept {
        if (auto* sample = legacy_dispatch_audit::current) ++sample->refreshes;
        const auto previous = phase; phase = Phase::Refreshing;
        const auto result = Boundary([&]() -> MmsResult {
            if (retiring || !Bound()) return MMS_E_NOT_READY;
            if (!Readable()) return MMS_E_BUSY;
            auto next = capture();
            if (retiring || !Bound()) return MMS_E_NOT_READY;
            if (!Readable()) return MMS_E_BUSY;
            if (!next || next->Descriptor().sceneGeneration != app.SceneGeneration() ||
                next->Descriptor().sceneRevision != app.SceneRevision() || next->Root().currentFrame != app.CurrentFrame()) return MMS_E_STALE;
            if (!view) view = std::make_shared<LegacySceneMemoryView>(ordinary);
            else if ((!history || ordinary) && view->HasChanges()) view->DiscardChanges();
            view->Refresh(std::move(next));
            captured = true;
            retryRefresh = false;
            return MMS_OK;
        });
        phase = previous;
        return result;
    }
    void Close() noexcept {
        RollbackDrag();
        if (permit) permit->allowed = false;
        ClearParentProjection();
        phase = Phase::Closed; view.reset(); permit.reset(); close.reset();
    }
    void Cleanup(Result& result) noexcept {
        // Both failed preparation and failed callbacks discard only the owned
        // projection. A successful commit is never reverted here.
        if (view) {
            const auto cleanup = Boundary([&]() -> MmsResult { view->DiscardChanges(); return MMS_OK; });
            if (cleanup != MMS_OK) { retryRefresh = true; if (!result.result) result.result = cleanup; }
        }
        if (permit) permit->allowed = false;
        ClearParentProjection();
        if (retiring) Close();
        else { phase = Phase::Idle; permit.reset(); close.reset(); }
    }
};
MmsResult LegacySceneSession::Impl::ParentSourceProof::Query(MmsSceneEditSourceV1& out) const noexcept {
    const auto fault = parent_admission_probe::SourceQuery::fault;
    using parent_admission_probe::Fault;
    if (fault == Fault::None) return QueryCurrent(out);
    return Boundary([&]() -> MmsResult {
        // Validate the borrowed owner with the normal permit and capture checks
        // before accessing it. Mutate one input and run that same query again.
        MmsSceneEditSourceV1 baseline{};
        const auto before = QueryCurrent(baseline);
        if (before) return before;
        if (!(baseline.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE)) { out = baseline; return MMS_OK; }
        auto& state = *owner;
        const auto token = permit.lock();
        switch (fault) {
        case Fault::Source: token->allowed = false; break;
        case Fault::Scene: state.scene ^= 1; break;
        case Fault::Frame: state.frame ^= 1; break;
        case Fault::History: state.journalRevision ^= 1; break;
        case Fault::View: state.view->DiscardChanges(); break;
        default: break;
        }
        const auto after = QueryCurrent(out);
        uint64_t actualHistory = 0;
        const auto historyResult = state.history->Revision(actualHistory);
        runtime_log::Trace("CARD_D_ADMISSION proof mode=%s pid=%lu before=%d after=%d permit=%d initialCurrent=%d viewCurrent=%d "
            "expectedScene=%llu actualScene=%llu expectedFrame=%d actualFrame=%d expectedHistory=%llu actualHistory=%llu historyResult=%d",
            parent_admission_probe::Name(fault), GetCurrentProcessId(), int(before), int(after), token->allowed,
            state.InitialCurrent(), state.view->IsCurrent(*state.parentEdits), state.scene, state.app.SceneGeneration(),
            state.frame, state.app.CurrentFrame(), state.journalRevision, actualHistory, int(historyResult));
        return after;
    });
}
MmsResult LegacySceneSession::Impl::ParentSourceProof::QueryCurrent(MmsSceneEditSourceV1& out) const noexcept {
    if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
    const auto token = permit.lock();
    // Revoke and test the independently owned permit before dereferencing the
    // borrowed session. No native scene address crosses the public service.
    if (!token || !token->allowed) return MMS_E_STALE;
    return Boundary([&]() -> MmsResult {
        auto& state = *owner;
        if (state.retiring || state.permit != token || !state.ordinary || !state.writable ||
            state.failure || state.reentered || !state.captured || !state.view || !state.InitialCurrent()) return MMS_E_STALE;
        uint32_t flags = MMS_SCENE_EDIT_SOURCE_READABLE;
        if (state.phase == Phase::Finishing) {
            if (!state.parentEdits || !state.view->IsCurrent(*state.parentEdits)) return MMS_E_STALE;
            // Validate the captured model metadata as well as the isolated
            // callback's byte images. The provider separately checks the
            // original values and key links for the requested channels.
            for (const auto& block : state.parentEdits->Blocks()) {
                if (!block.storageType) continue;
                MmsDisplayKeySetV1 display{};
                uint32_t displaySlot = UINT32_MAX;
                if (state.view->DisplayKeyBlockOwner(block,display,displaySlot)) {
                    // A child-only write has no changed key header. The
                    // provider checks its slot, parent IDs and source bytes.
                    if (display.frame != state.frame || display.sceneRevision != state.parentEdits->SceneRevision())
                        return MMS_E_STALE;
                    continue;
                }
                MmsBoneKeySetV1 sample{};
                int32_t mode = 0;
                const bool flagsBlock = state.view->BoneEditBlockOwner(block,sample,mode);
                if (flagsBlock || *block.storageType == typeid(mdl::BoneRecord) || *block.storageType == typeid(mdl::BoneKey)) {
                    const bool bound = flagsBlock ? mode == state.app.PlaybackPhysicsMode() :
                        *block.storageType == typeid(mdl::BoneKey)
                        ? state.view->BoneKeyBlockOwner(block,sample)
                        : state.view->BonePoseBlockOwner(block,sample);
                    if (!bound) return MMS_E_STALE;
                    const auto* model = mdl::Mdl(state.app.ModelSlot(sample.modelSlot));
                    if (!model || !state.view->BoneSourceCurrent(sample.modelSlot,*model,
                            mdl::BoneKeyPoolIdentity(model->boneKeys))) return MMS_E_STALE;
                } else if (*block.storageType == typeid(mdl::MorphKey)) {
                    // The proof can be queried while the Facade is already
                    // submitting. Verify the immutable binding here. The
                    // provider checks the live owner, generation and rows.
                    MmsMorphKeySetV1 keys{};
                    if (!state.view->MorphKeyBlockOwner(block,keys) || keys.frame != state.frame ||
                        keys.sceneRevision != state.parentEdits->SceneRevision()) return MMS_E_STALE;
                } else if (*block.storageType == typeid(mdl::MorphRecord)) {
                    MmsLocalMorphViewV1 sample{};
                    if (!state.view->MorphBlockOwner(block,sample)) return MMS_E_STALE;
                    const auto* model = mdl::Mdl(state.app.ModelSlot(sample.modelSlot));
                    if (!model || !state.view->MorphSourceCurrent(sample.modelSlot,*model,
                            mdl::MorphKeyPoolIdentity(model->morphKeys))) return MMS_E_STALE;
                }
            }
            flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
        } else if (state.phase != Phase::Callback || !state.Readable()) return MMS_E_NOT_READY;
        const MmsSceneEditSourceV1 candidate{{sizeof(candidate), 1, 0}, 0, MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, flags};
        out = candidate;
        return MMS_OK;
    });
}
LegacySceneSession::LegacySceneSession(MMDApp& app, SharedHistory& history, Capture capture)
    : impl_(std::make_unique<Impl>(app, &history, std::move(capture))) {}
LegacySceneSession::LegacySceneSession(MMDApp& app, SharedHistory& history, Scope scope, Capture capture)
    : impl_(std::make_unique<Impl>(app, &history, std::move(capture), scope == Scope::Ordinary)) {}
LegacySceneSession::LegacySceneSession(MMDApp& app, SharedHistory* history, Scope scope, LegacyMmdLayout layout)
    : impl_(std::make_unique<Impl>(app, history, Capture{}, scope == Scope::Ordinary, layout)) {}
LegacySceneSession::LegacySceneSession(MMDApp& app, Capture capture)
    : impl_(std::make_unique<Impl>(app, nullptr, std::move(capture))) {}
LegacySceneSession::~LegacySceneSession() = default;
bool LegacySceneSession::UsesHistory() const noexcept { return impl_->history && !impl_->ordinary; }
std::shared_ptr<const LegacySceneMemory> LegacySceneSession::FreezeWorkerScene() const {
    auto& s = *impl_;
    if (!s.Thread() || s.retiring || !s.Bound() || !s.Readable()) return {};
    if (auto* sample = legacy_dispatch_audit::current) ++sample->workerSnapshots;
    auto snapshot = CaptureScene(s.app, false, s.layout);
    if (s.retiring || !s.Bound() || !s.Readable() ||
        snapshot->Descriptor().sceneGeneration != s.app.SceneGeneration() ||
        snapshot->Descriptor().sceneRevision != s.app.SceneRevision() ||
        snapshot->Root().currentFrame != s.app.CurrentFrame()) return {};
    return snapshot;
}
MmsResult LegacySceneSession::Begin(SharedHistory::NativeIntent intent) noexcept {
    auto& s = *impl_;
    if (!s.Thread()) return MMS_E_THREAD;
    if (intent != SharedHistory::NativeIntent::Adjustment && intent != SharedHistory::NativeIntent::ExplicitCommit) return MMS_E_ARGUMENT;
    if (s.retiring || s.phase == Impl::Phase::Closed || !s.Bound()) return MMS_E_NOT_READY;
    if (s.phase == Impl::Phase::Callback) {
        if (s.depth == UINT_MAX) return MMS_E_NOT_READY;
        if (s.ordinary && (s.writable || s.input.active)) s.reentered = true;
        ++s.depth; return MMS_OK;
    }
    if (s.phase != Impl::Phase::Idle) return MMS_E_BUSY;
    s.captured = false;
    s.reentered = false;
    s.writable = s.history && (!s.ordinary || intent == SharedHistory::NativeIntent::ExplicitCommit);
    s.cameraMode = s.app.CameraMode() != 0;
    if (!s.writable) {
        if (!s.Readable()) return MMS_E_BUSY;
        s.failure = MMS_OK;
        s.scene = s.app.SceneGeneration(); s.revision = s.app.SceneRevision(); s.frame = s.app.CurrentFrame();
        s.depth = 1; s.phase = Impl::Phase::Callback;
        return MMS_OK;
    }
    const auto result = Boundary([&]() -> MmsResult {
        if (!s.Readable()) return MMS_E_BUSY;
        if (auto check = s.history->CheckNativeNavigation()) return check;
        // Unscoped writes must not be silently discarded at a later Begin.
        if (!s.ordinary && s.view && s.view->HasChanges()) return MMS_E_STALE;
        s.failure = MMS_OK;
        s.intent = intent;
        s.close = std::make_unique<ScopedSceneCloseDeferral>(s.app);
        s.permit = std::make_shared<PublicationPermit>();
        if (s.ordinary) {
            // Capture provenance once. Operations that require it fail closed
            // when no source could be acquired.
            try { s.parentSource = EnterFacadeEditSource(std::make_shared<Impl::ParentSourceProof>(s, s.permit)); }
            catch (const std::bad_alloc&) { s.parentCaptureResult = MMS_E_MEMORY; }
            catch (...) { s.parentCaptureResult = MMS_E_NOT_READY; }
        }
        s.binding = BoundNativePoseGeneration(&s.app); s.journalEpoch = s.history->NativeEpoch();
        if (auto check = s.history->Revision(s.journalRevision)) return check;
        s.scene = s.app.SceneGeneration(); s.revision = s.app.SceneRevision(); s.frame = s.app.CurrentFrame();
        if ((!s.ordinary && s.view) || s.retryRefresh) if (auto check = s.Refresh()) return check;
        if (s.failure) return s.failure;
        if (!s.InitialCurrent()) return MMS_E_STALE;
        s.depth = 1; s.phase = Impl::Phase::Callback;
        return MMS_OK;
    });
    if (result) { if (s.retiring) s.Close(); else {
        if (s.permit) s.permit->allowed = false;
        s.ClearParentProjection(); s.permit.reset(); s.close.reset();
    } }
    return result;
}
bool LegacySceneSession::PrepareKeyboardInput(bool allow) noexcept {
    auto& s = *impl_;
    if (!s.InputReady()) return false;
    s.input.Begin(s.app, s.view->Root(), s.view->Layout(), allow && !s.drag && s.InputJournal(), false);
    return s.input.allowed;
}
bool LegacySceneSession::CameraDragCurrent() const noexcept {
    auto& s = *impl_;
    uint64_t journal = 0;
    return s.Thread() && s.drag && !s.retiring && s.Bound() && s.Readable() &&
        s.app.CameraMode() && !s.app.state.followCameraEnabled && s.drag->SameSource(s) &&
        s.history->NativeEpoch() == s.drag->epoch && !s.history->Revision(journal) && journal == s.drag->journal &&
        OrdinaryPluginSceneEditReady(s.app, false, s.app.MainWindow());
}
void LegacySceneSession::CancelCameraDrag() noexcept {
    auto& s = *impl_;
    if (!s.Thread()) return;
    if (s.input.active && s.input.mouse) Cancel();
    s.RollbackDrag();
}
bool LegacySceneSession::PrepareMouseCancel() noexcept {
    auto& s = *impl_;
    if (!s.InputReady()) return false;
    s.input.Begin(s.app, s.view->Root(), s.view->Layout(), false, true, true);
    return true;
}
bool LegacySceneSession::PrepareMouseInput(MouseAction action, bool eligible) noexcept {
    auto& s = *impl_;
    if (!s.InputReady()) return false;
    if (action == MouseAction::Press)
        eligible = eligible && !s.drag && !GetCapture();
    else if (!eligible || !CameraDragCurrent()) return false;
    s.mouseAction = action;
    s.input.Begin(s.app, s.view->Root(), s.view->Layout(), eligible && s.InputJournal(), true);
    return s.input.allowed;
}
std::shared_ptr<void> LegacySceneSession::Acquire() noexcept {
    auto& s = *impl_;
    if (!s.Thread() || s.phase != Impl::Phase::Callback || s.retiring || s.failure) return {};
    // A mouse notification spans the complete observer chain. A later getter
    // refreshes the rest of the scene once, preserving earlier pose writes.
    if (s.input.active && s.input.mouse) {
        if (!s.InitialCurrent() || !s.Readable() || s.depth != 1) { s.failure = MMS_E_STALE; return {}; }
        if (!s.captured) {
            s.input.Restore(s.view->Root());
            s.failure = Boundary([&]() -> MmsResult {
                if (s.view->HasChanges(true)) {
                    s.view->DiscardChanges();
                    return MMS_E_UNSUPPORTED;
                }
                if (auto result = s.Refresh()) return result;
                if (!s.InitialCurrent()) return MMS_E_STALE;
                s.input.Project(s.view->Root());
                return MMS_OK;
            });
            if (s.failure) { s.RollbackDrag(); return {}; }
        }
        return std::shared_ptr<void>(s.view, s.view->Root());
    }
    // A fresh keyboard getter requests the normal complete read-only projection.
    if (s.input.active) {
        s.input.Restore(s.view->Root());
    }
    if (!s.InitialCurrent() || !s.Readable()) { s.failure = MMS_E_STALE; return {}; }
    if (((!s.history || s.ordinary) && !s.captured) || !s.view || !s.view->Root())
        if (auto result = s.Refresh()) { s.failure = result; return {}; }
    if (s.failure) return {};
    if (!s.InitialCurrent()) { s.failure = MMS_E_STALE; return {}; }
    s.CaptureParentProjection();
    return std::shared_ptr<void>(s.view, s.view->Root());
}
LegacySceneSession::Result LegacySceneSession::End(bool accept, bool handled) noexcept {
    auto& s = *impl_; Result outcome;
    if (!s.Thread()) { outcome.result = MMS_E_THREAD; return outcome; }
    if (s.phase != Impl::Phase::Callback || !s.depth) { outcome.result = MMS_E_NOT_READY; return outcome; }
    if (!accept && !s.failure) s.failure = MMS_E_FAILED;
    if (--s.depth) { outcome.result = s.failure; return outcome; }
    outcome.finishedOuterCallback = true;
    s.phase = Impl::Phase::Finishing;
    if (s.input.active) {
        const bool changed = s.input.Restore(s.view->Root());
        const bool mouse = s.input.mouse;
        outcome.result = Boundary([&]() -> MmsResult {
            // Even a cancelled or read-only input may have left other fields
            // dirty. Reject mixed edits and leave the next reader a clean view.
            if (s.view->HasChanges(true)) {
                s.view->DiscardChanges();
                return s.failure ? s.failure : MMS_E_UNSUPPORTED;
            }
            if (!accept || !handled || s.failure || s.retiring) return s.failure;
            if (!mouse && !changed) return MMS_OK;
            if (s.reentered || !s.InitialCurrent() || !s.Bound() || s.binding != BoundNativePoseGeneration(&s.app) ||
                s.journalEpoch != s.history->NativeEpoch()) return MMS_E_STALE;
            if (mouse) {
                if (!s.input.allowed) return MMS_E_STALE;
                if (s.mouseAction == MouseAction::Press) {
                    if (changed || !s.input.Current(s.app)) return MMS_E_UNSUPPORTED;
                    s.drag.emplace(Impl::Drag{s.input, s.scene, s.revision, s.binding, s.journalEpoch,
                                             s.journalRevision, s.frame});
                    return MMS_OK;
                }
                if (!CameraDragCurrent() || !s.drag->pose.Preview(s.app, s.input)) return MMS_E_STALE;
                if (s.mouseAction == MouseAction::Move) {
                    if (changed) updates::RequestViewport(&s.app);
                    return MMS_OK;
                }
                // Publish from the original pose, so all move samples form a
                // single undo step and a failed reservation leaves no preview.
                s.input = s.drag->pose;
                s.RollbackDrag();
            }
            std::shared_ptr<HistoryChange> change;
            if (auto r = s.input.Plan(s.app, *s.history, s.journalRevision, change)) return r;
            if (!change) return MMS_OK;
            if (auto r = GuardOrdinaryTimelineChange(s.app, *s.history, -1, change,
                                                     mouse ? s.app.MainWindow() : nullptr)) return r;
            s.permit = std::make_shared<PublicationPermit>();
            auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
            std::unique_ptr<SharedHistory::NativeTransaction> transaction;
            if (auto r = s.history->PrepareNative(kLegacyCameraHistoryLabel, guarded, transaction,
                                                 SharedHistory::NativeIntent::Adjustment)) return r;
            if (auto r = s.history->CommitNative(std::move(transaction))) return r;
            outcome.committed = true;
            outcome.effects = s.history->LastPublicationEffects();
            if (s.history->Mode() == SharedHistory::RecordingMode::AllOperations)
                DiscardOrdinaryTimelineRedo(s.app, -1);
            return MMS_OK;
        });
        if (mouse && (outcome.result || !accept || !handled || s.retiring)) s.RollbackDrag();
        if (s.permit) s.permit->allowed = false;
        s.permit.reset();
        if (s.retiring) s.Close();
        else s.phase = Impl::Phase::Idle;
        return outcome;
    }
    if (!s.writable || (s.ordinary && (!s.captured || !handled))) {
        // The consumer sees a private C++ view. Legacy writes cannot leak to
        // the live scene while ordinary native edits use their legacy rings.
        outcome.result = s.failure;
        if (s.writable || s.captured) s.Cleanup(outcome);
        else if (s.retiring) s.Close();
        else s.phase = Impl::Phase::Idle;
        return outcome;
    }
    outcome.result = Boundary([&]() -> MmsResult {
        if (s.retiring) return MMS_E_NOT_READY;
        if (s.failure) return s.failure;
        if (!s.view || !s.view->HasChanges()) return MMS_OK;
        if (s.reentered) return MMS_E_STALE;
        if (!s.InitialCurrent()) return MMS_E_STALE;
        auto edits = std::make_shared<LegacySceneMemoryEdits>(s.view->CaptureEdits());
        {
            LegacyNavWriteback nav{};
            const MmsResult navDecode = DecodeLegacyNavWriteback(*edits, nav);
            if (navDecode != MMS_E_UNSUPPORTED) {
                if (navDecode != MMS_OK) return navDecode;
                if (!nav.Any()) return MMS_OK;
                if (auto navApply = ApplyLegacyNavWriteback(s.app, nav)) return navApply;
                outcome.committed = true;
                outcome.effectsAppliedByProvider = true;
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
#if !MMD_ORIGINAL_PROFILE
        {
            std::int32_t physicsMode = 0;
            const MmsResult pmDecode = DecodeLegacyPhysicsModeWriteback(*edits, physicsMode);
            if (pmDecode != MMS_E_UNSUPPORTED) {
                if (pmDecode != MMS_OK) return pmDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanPhysicsMode(s.app, physicsMode, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative({"Legacy physics mode", HistoryKind::Scene},
                        guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            bool floorEnabled = false;
            const MmsResult flDecode = DecodeLegacyFloorWriteback(*edits, floorEnabled);
            if (flDecode != MMS_E_UNSUPPORTED) {
                if (flDecode != MMS_OK) return flDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanFloor(s.app, floorEnabled, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative({"Legacy floor collision", HistoryKind::Scene},
                        guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            unsigned displayField = 0;
            bool displayEnabled = false;
            const MmsResult dfDecode = DecodeLegacyDisplayFlagWriteback(*edits, displayField, displayEnabled);
            if (dfDecode != MMS_E_UNSUPPORTED) {
                if (dfDecode != MMS_OK) return dfDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanProjectDisplayFlag(s.app, displayField, displayEnabled, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                const NativeHistoryAction labels[] = {
                    kGridDisplayHistoryLabel, kProjectedShadowHistoryLabel,
                    kTransparentShadowHistoryLabel, kBlackBackgroundHistoryLabel};
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(labels[displayField], guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            std::int32_t shadowMode = 0;
            const MmsResult smDecode = DecodeLegacySelfShadowModeWriteback(*edits, shadowMode);
            if (smDecode != MMS_E_UNSUPPORTED) {
                if (smDecode != MMS_OK) return smDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanSelfShadowMode(s.app, shadowMode, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(kShadowModeHistoryLabel, guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            float shadowDistance = 0.0f;
            const MmsResult sdDecode = DecodeLegacySelfShadowDistanceWriteback(*edits, shadowDistance);
            if (sdDecode != MMS_E_UNSUPPORTED) {
                if (sdDecode != MMS_OK) return sdDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanSelfShadowDistance(s.app, shadowDistance, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(kShadowDistanceHistoryLabel, guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            bool orthographic = false;
            const MmsResult cpDecode = DecodeLegacyCameraProjectionWriteback(*edits, orthographic);
            if (cpDecode != MMS_E_UNSUPPORTED) {
                if (cpDecode != MMS_OK) return cpDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanCameraProjection(s.app, orthographic, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(kCameraProjectionHistoryLabel, guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            float cameraFov = 0.0f;
            const MmsResult cfDecode = DecodeLegacyCameraFovWriteback(*edits, cameraFov);
            if (cfDecode != MMS_E_UNSUPPORTED) {
                if (cfDecode != MMS_OK) return cfDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanCameraFov(s.app, cameraFov, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(kCameraFovHistoryLabel, guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        {
            std::array<float, 3> lightDir{};
            unsigned lightMask = 0;
            const MmsResult ldDecode = DecodeLegacyLightDirectionWriteback(*edits, lightDir, lightMask);
            if (ldDecode != MMS_E_UNSUPPORTED) {
                if (ldDecode != MMS_OK) return ldDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanLightDirection(s.app, lightDir, lightMask, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(kLightPoseFieldHistoryLabel, guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
        if (!s.ordinary) {
            std::array<float, 7> cameraPose{};
            unsigned cameraMask = 0;
            const MmsResult cpPoseDecode = DecodeLegacyCameraPoseWriteback(*edits, cameraPose, cameraMask);
            if (cpPoseDecode != MMS_E_UNSUPPORTED) {
                if (cpPoseDecode != MMS_OK) return cpPoseDecode;
                if (!s.history) return MMS_E_NOT_READY;
                std::shared_ptr<HistoryChange> change;
                if (auto r = PlanCameraPose(s.app, cameraPose, cameraMask, change)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!change) {
                    s.view->DiscardChanges();
                    s.retryRefresh = true;
                    return s.Refresh();
                }
                auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
                std::unique_ptr<SharedHistory::NativeTransaction> transaction;
                if (auto r = s.history->PrepareNative(kCameraPoseFieldHistoryLabel, guarded, transaction, s.intent)) return r;
                if (s.retiring) return MMS_E_NOT_READY;
                if (!s.InitialCurrent() || !s.view->IsCurrent(*edits)) return MMS_E_STALE;
                if (auto r = s.history->CommitNative(std::move(transaction))) return r;
                outcome.committed = true;
                outcome.effects = s.history->LastPublicationEffects();
                outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
                s.view->DiscardChanges();
                s.retryRefresh = true;
                return s.Refresh();
            }
        }
#endif
        const bool accessoryBlock = std::any_of(edits->Blocks().begin(), edits->Blocks().end(), [](const auto& block) {
            return block.storageType && *block.storageType == typeid(mdl::AccessoryRecord);
        });
        if (s.ordinary && accessoryBlock) {
            if (!s.parentProjection) return s.parentCaptureResult;
            s.parentEdits = edits;
            std::vector<facade_native::ParentProjectionBlock> blocks;
            blocks.reserve(edits->Blocks().size() + (!edits->Meshes().empty() ? 1u : 0u));
            for (const auto& block : edits->Blocks()) {
                unsigned slot = 0;
                const bool accessory = s.view->AccessoryProjectionSlot(block, slot);
                blocks.push_back({{sizeof(facade_native::ParentProjectionBlock), 1, 0},
                    accessory ? facade_native::parentProjectionAccessoryBlock : 0u, accessory ? int32_t(slot) : -1,
                    {block.before.data(), block.before.size()}, {block.after.data(), block.after.size()}});
            }
            // Unsupported resource changes are members of the same input;
            // omitting one here would turn a mixed callback into a partial edit.
            if (!edits->Meshes().empty()) blocks.push_back({{sizeof(facade_native::ParentProjectionBlock), 1, 0}, 0, -1, {}, {}});
            if (blocks.size() > UINT32_MAX) return MMS_E_MEMORY;
            uint32_t changed = 0;
            if (auto result = ApplyFacadeAccessoryParents(s.parentProjection, blocks.data(), uint32_t(blocks.size()), changed)) return result;
            if (!changed) return MMS_OK;
            outcome.committed = true;
            outcome.effectsAppliedByProvider = true;
            outcome.effects = s.history->LastPublicationEffects();
            outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
            s.view->DiscardChanges();
            s.retryRefresh = true;
            return s.Refresh();
        }
        if (s.ordinary && !s.cameraMode) {
            const bool displayBlock = std::any_of(edits->Blocks().begin(), edits->Blocks().end(), [&](const auto& block) {
                MmsDisplayKeySetV1 header{};
                uint32_t slot = UINT32_MAX;
                return s.view->DisplayKeyBlockOwner(block,header,slot);
            });
            const bool keyBlock = std::any_of(edits->Blocks().begin(), edits->Blocks().end(), [](const auto& block) {
                return block.storageType && *block.storageType == typeid(mdl::BoneKey);
            });
            const bool morphKeysOnly = !edits->Blocks().empty() &&
                std::all_of(edits->Blocks().begin(), edits->Blocks().end(), [](const auto& block) {
                return block.storageType && *block.storageType == typeid(mdl::MorphKey);
            });
            const auto submit = [&](auto projection, auto apply) -> MmsResult {
                if (auto r = projection.Decode(*s.view,*edits)) return r;
                if (!projection.batch.modelCount) return MMS_OK;
                if (!s.parentSource) return s.parentCaptureResult;
                s.parentEdits = edits;
                const auto result = apply(projection.batch);
                s.parentEdits.reset();
                return result;
            };
            // Send the complete diff. Mixed edits must never commit just the
            // recognized display columns and silently discard other fields.
            const auto result = displayBlock ? submit(LegacyDisplayKeyProjection{},ApplyFacadeDisplayKeys)
                : morphKeysOnly ? submit(LegacyMorphKeyProjection{},ApplyFacadeMorphKeys)
                : keyBlock ? submit(LegacyBoneKeyProjection{},ApplyFacadeBoneKeys)
                           : submit(LegacyPoseProjection{},ApplyFacadePoseBatch);
            if (result) return result;
            outcome.committed = true;
            outcome.effectsAppliedByProvider = true;
            outcome.effects = s.history->LastPublicationEffects();
            outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
            s.view->DiscardChanges();
            s.retryRefresh = true;
            return s.Refresh();
        }
        std::shared_ptr<HistoryChange> change;
        const bool ordinaryCameraMode = s.ordinary && s.cameraMode;
        auto cameraEdit = LegacyCameraModeEdit::Light;
        const auto planned = ordinaryCameraMode
            ? PlanLegacyOrdinaryCameraModeEdit(s.app, *s.history, s.view, edits, change, cameraEdit)
            : PlanLegacySceneEdit(s.app, *s.history, s.view, edits, change);
        if (planned) return planned;
        if (s.retiring) return MMS_E_NOT_READY;
        if (!change) return MMS_OK;
        auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        NativeHistoryAction label = "legacy scene callback";
        if (s.ordinary) {
            if (cameraEdit == LegacyCameraModeEdit::Keys) label = kCameraMotionRangeHistoryLabel;
            else if (cameraEdit == LegacyCameraModeEdit::Pose) label = kLegacyCameraHistoryLabel;
            else label = kLegacyLightingHistoryLabel;
        }
        if (auto result = s.history->PrepareNative(label, guarded, transaction, s.intent)) return result;
        if (s.retiring) return MMS_E_NOT_READY;
        if (cameraEdit != LegacyCameraModeEdit::Light && (!s.InitialCurrent() || !s.view->IsCurrent(*edits))) return MMS_E_STALE;
        if (auto result = s.history->CommitNative(std::move(transaction))) return result;
        outcome.committed = true; outcome.effects = s.history->LastPublicationEffects();
        outcome.physicsReset = s.history->LastPublicationRequiresPhysicsReset();
        s.view->DiscardChanges();
        s.retryRefresh = true;
        return s.Refresh();
    });
    if (s.failure && !outcome.committed) outcome.result = s.failure;
    if (s.retiring && !outcome.committed) outcome.result = MMS_E_NOT_READY;
    s.Cleanup(outcome);
    return outcome;
}
bool LegacySceneSession::Cancel() noexcept {
    auto& s = *impl_;
    if (!s.Thread() || s.phase == Impl::Phase::Idle || s.phase == Impl::Phase::Closed) return false;
    s.failure = MMS_E_FAILED;
    if (s.permit) s.permit->allowed = false;
    if (s.parentProjection) CancelFacadeAccessoryParents(s.parentProjection);
    return true;
}
std::shared_ptr<void> LegacySceneSession::RetainStorage() noexcept {
    auto& s = *impl_;
    if (!s.Thread() || !s.view) return {};
    return std::shared_ptr<void>(s.view, s.view->Root());
}
bool LegacySceneSession::Retire() noexcept {
    auto& s = *impl_;
    if (!s.Thread()) return false;
    s.retiring = true;
    if (s.permit) s.permit->allowed = false;
    if (s.parentProjection) CancelFacadeAccessoryParents(s.parentProjection);
    if (s.depth || s.phase == Impl::Phase::Refreshing || s.phase == Impl::Phase::Finishing) return false;
    s.Close(); return true;
}
}
