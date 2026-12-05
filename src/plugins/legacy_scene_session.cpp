#include "legacy_scene_session.hpp"
#include "native_pose_scope.hpp"
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "legacy_native_client.hpp"
#include "parent_admission_probe.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include <algorithm>
#include <array>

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
std::unique_ptr<LegacySceneMemory> CaptureScene(MMDApp& app, bool accessoryMeshes) {
    LegacyMemoryCapacities caps;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (const auto* model = mdl::Mdl(app.ModelSlot(i)))
            caps.models[i] = {mdl::BoneKeyCapacity(*model), mdl::MorphKeyCapacity(*model),
                mdl::KeyPoolCapacity(model->displayKeys), mdl::BoneKeyPoolIdentity(model->boneKeys), mdl::MorphKeyPoolIdentity(model->morphKeys)};
        caps.accessories[i] = mdl::KeyPoolCapacity(app.AccessoryKeyTracks()[i]);
    }
    caps.camera = mdl::KeyPoolCapacity(app.CameraKeys());
    caps.light = mdl::KeyPoolCapacity(static_cast<mdl::LightKey*>(app.state.lightKeyTrack));
    caps.lightIdentity = mdl::KeyPoolIdentity(app.LightKeys());
    caps.shadow = mdl::KeyPoolCapacity(static_cast<mdl::SelfShadowKey*>(app.state.selfShadowKeyTrack));
    caps.gravity = mdl::KeyPoolCapacity(static_cast<mdl::GravityKey*>(app.state.gravityKeyTrack));
    return std::make_unique<LegacySceneMemory>(app.state, caps, app.SceneGeneration(), app.SceneRevision(), true,
        &app.SceneLight(), accessoryMeshes, ProjectFacadeEditorFlags);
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
    Impl(MMDApp& a, SharedHistory* h, Capture c, bool normal = false)
        : app(a), history(h), ordinary(normal), capture(std::move(c)) {
        if (!capture) capture = [&a, meshes = h && !normal] { return CaptureScene(a, meshes); };
    }
    ~Impl() {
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
        const auto previous = phase; phase = Phase::Refreshing;
        const auto result = Boundary([&]() -> MmsResult {
            if (retiring || !Bound()) return MMS_E_NOT_READY;
            if (!Readable()) return MMS_E_BUSY;
            auto next = capture();
            if (retiring || !Bound()) return MMS_E_NOT_READY;
            if (!Readable()) return MMS_E_BUSY;
            if (!next || next->Descriptor().sceneGeneration != app.SceneGeneration() ||
                next->Descriptor().sceneRevision != app.SceneRevision() || next->Root().currentFrame != app.CurrentFrame()) return MMS_E_STALE;
            if (!view) view = std::make_shared<LegacySceneMemoryView>();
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
LegacySceneSession::LegacySceneSession(MMDApp& app, Capture capture)
    : impl_(std::make_unique<Impl>(app, nullptr, std::move(capture))) {}
LegacySceneSession::~LegacySceneSession() = default;
bool LegacySceneSession::UsesHistory() const noexcept { return impl_->history && !impl_->ordinary; }
std::shared_ptr<const LegacySceneMemory> LegacySceneSession::FreezeWorkerScene() const {
    auto& s = *impl_;
    if (!s.Thread() || s.retiring || !s.Bound() || !s.Readable()) return {};
    auto snapshot = CaptureScene(s.app, false);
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
        if (s.ordinary && s.writable) s.reentered = true;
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
            // Additional bridge availability does not disable established
            // read/bone/camera paths. Missing provenance still rejects parents.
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
std::shared_ptr<void> LegacySceneSession::Acquire() noexcept {
    auto& s = *impl_;
    if (!s.Thread() || s.phase != Impl::Phase::Callback || s.retiring || s.failure) return {};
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
        std::shared_ptr<HistoryChange> change;
        const bool ordinaryCameraMode = s.ordinary && s.cameraMode;
        auto cameraEdit = LegacyCameraModeEdit::Light;
        const auto planner = s.ordinary ? PlanLegacyOrdinaryBoneEdit : PlanLegacySceneEdit;
        const auto planned = ordinaryCameraMode
            ? PlanLegacyOrdinaryCameraModeEdit(s.app, *s.history, s.view, edits, change, cameraEdit)
            : planner(s.app, *s.history, s.view, edits, change);
        if (planned) return planned;
        if (s.retiring) return MMS_E_NOT_READY;
        if (!change) return MMS_OK;
        auto guarded = std::make_shared<GuardedChange>(std::move(change), s.permit);
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        NativeHistoryAction label = "legacy scene callback";
        if (s.ordinary) {
            if (!s.cameraMode) label = kLegacyBoneHistoryLabel;
            else if (cameraEdit == LegacyCameraModeEdit::Keys) label = kCameraMotionRangeHistoryLabel;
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
