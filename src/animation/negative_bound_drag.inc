// Private signed timeline preview. Both storage halves share one exact offset
// and common transaction; no mouse sample writes live pools or private rings.
#if !MMD_ORIGINAL_PROFILE
bool DragReady(MMDApp& app, bool replay = false) noexcept {
    const bool publication = replay && plugins::NativeObjectPublicationAuthorized(&app);
    const auto capture = GetCapture();
    return !app.sceneRecoveryPending && !app.PlaybackActive() && !app.FrameStepPlayback() &&
        !app.state.recordPlaybackStartPending && (publication || (!app.SceneMutationInProgress() && !bake::UiLocked())) &&
        !SceneSaveBlocksEdits() && (!capture || (!replay && capture == app.MainWindow())) &&
        !app.FrameRangeDialog() && !app.state.frameCopyDialog && !app.RecordingWindow() &&
        !app.GravitySettingDialog() && !app.GroundShadowColorDialog() && !app.AccessoryOrderArray() &&
        !app.state.accessoryEditDialogOpen && !plugins::NativeModelOutlineDialogBlocks(app) &&
        app.CurrentFrame() >= frame_limits::minimum && app.CurrentFrame() <= frame_limits::maximum;
}
using DragTrack = std::tuple<unsigned char*, const void*, int, bool>;
DragTrack TrackOf(const Key& key) { return {key.model, key.identity, key.target, key.morph}; }
struct BoundDrag final : MoveGesture {
    MMDApp* app = nullptr;
    bool committing = false;
    uint64_t keyRevision = 0;
    plugins::SharedHistory* history = nullptr;
    uint64_t binding = 0, scene = 0, revision = 0, epoch = 0, journalRevision = 0;
    int frame = 0;
    bool camera = false;
    unsigned slot = 0;
    HWND capture = nullptr;
    std::shared_ptr<const char> lifetime;
    std::vector<Key> before, preview;
    std::unique_ptr<plugins::KeyMoveSource> nativeSource;
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
    bool Current(MMDApp& app, const State& state) const noexcept {
        uint64_t current = 0;
        if (!nativeSource || !nativeSource->IsCurrent()) return false;
        if (plugins::BoundNativePoseHistory(&app) != history || plugins::BoundNativePoseGeneration(&app) != binding ||
            app.SceneGeneration() != scene || app.SceneRevision() != revision || app.CurrentFrame() != frame ||
            (app.CameraMode() != 0) != camera || (!camera && app.SelectedModelSlot() != slot) || GetCapture() != capture ||
            history->NativeEpoch() != epoch || history->Revision(current) != MMS_OK || current != journalRevision ||
            state.lifetime != lifetime || keyRevision != state.keysGeneration || !SameKeys(state.keys, before)) return false;
        for (std::size_t i = 0; i < before.size(); ++i)
            if (before[i].selected != state.keys[i].selected ||
                (before[i].selected && InActiveTimeline(app, before[i]) && !CurrentKey(app, before[i]))) return false;
        return true;
    }
    bool IsCurrent() const noexcept override {
        if(!app||!DragReady(*app))return false;
        const auto found=states.find(app);
        return found!=states.end()&&(committing||found->second.boundDrag.get()==this)&&Current(*app,found->second);
    }
    // A weak journal reference keeps make_shared's control block alive after
    // the vectors and source snapshot have been released at gesture end.
    uint64_t RetainedBytes() const noexcept override {return sizeof(*this)+4*sizeof(void*);}
    static bool CurrentKey(MMDApp& app, const Key& key) noexcept { return negative_frames::Current(app, key); }
};
void BeginBoundDrag(MMDApp& app, State& state) noexcept {
    auto* history = plugins::BoundNativePoseHistory(&app);
    if (!history) return;
    state.boundDragOwned = true;
    const auto result = plugins::Boundary([&]() -> MmsResult {
        if (!DeletionSelectionPoolsReady(app)) return MMS_E_NOT_READY;

        if (!DragReady(app)) return MMS_E_NOT_READY;
        if (auto r = history->CheckNativeEdit()) return r;
        const auto bytes = detail::RetainedKeyBytes(state.keys);
        if (bytes > (std::min<uint64_t>)(history->MaxBytes(), 64ull * 1024 * 1024) / 3) return MMS_E_MEMORY;
        auto next = std::make_shared<BoundDrag>(); next->history = history; next->app = &app;
        next->keyRevision = state.keysGeneration;
        next->binding = plugins::BoundNativePoseGeneration(&app); next->scene = app.SceneGeneration();
        next->revision = app.SceneRevision(); next->epoch = history->NativeEpoch(); next->frame = app.CurrentFrame();
        next->camera = app.CameraMode() != 0; next->slot = app.SelectedModelSlot(); next->capture = GetCapture();
        if (auto r = history->Revision(next->journalRevision)) return r;
        next->lifetime = state.lifetime; next->before = state.keys;
        // Pin native zero dependencies at press, before a plugin can change
        // their payload, authoring, marks, cursor, live draft or parent lease.
        auto allowance = (std::min<uint64_t>)(history->MaxBytes(), 64ull * 1024 * 1024) - 3 * bytes;
        const auto captured = next->camera ? plugins::CaptureGlobalKeyMoveSource(app, allowance, next->nativeSource) :
            plugins::CaptureModelKeyMoveSource(app, next->slot, allowance, next->nativeSource);
        if (captured) return captured;
        if (!next->Current(app, state)) return MMS_E_STALE;
        state.boundDrag = std::move(next); return MMS_OK;
    });
    // Refusal owns the gesture too: never fall back to unjournaled writes.
    if (result) state.boundDragOwned = true;
}
void SampleBoundDrag(MMDApp& app, State& state, int offset) noexcept {
    const auto drag = state.boundDrag;
    const auto result = plugins::Boundary([&]() -> MmsResult {
        if (!drag || !drag->IsCurrent()) return MMS_E_STALE;
        if (auto r = drag->history->CheckNativeEdit()) return r;
        int effective = int(std::clamp(std::int64_t(offset), state.dragMin, state.dragMax));
        if (effective == state.dragOffset) return MMS_OK;
        std::shared_ptr<plugins::HistoryChange> change;
        const auto plan=[&](int value){return plugins::PlanSignedGestureKeyMove(app,*drag->history,value,change);};
        auto planned=effective?plan(effective):MMS_OK;
        if(planned==MMS_E_ARGUMENT) {
            // Exact-offset planners validate the monotone union of native and
            // authored-only points. Its admissible offsets form an interval
            // containing zero. Find the common nearest boundary; never clamp
            // participants independently or publish a partially accepted map.
            std::int64_t valid=0,invalid=effective;
            while(std::abs(invalid-valid)>1) {
                const auto trial=valid+(invalid-valid)/2;
                const auto r=plan(int(trial));
                if(!r)valid=trial;
                else if(r==MMS_E_ARGUMENT)invalid=trial;
                else return r;
            }
            effective=int(valid);planned=effective?plan(effective):MMS_OK;
        }
        if(planned)return planned;
        if(!effective||!change) {
            drag->transaction.reset();drag->preview.clear();state.dragOffset=0;return MMS_OK;
        }
        auto target=drag->before;
        for(const auto& item:state.dragging) {
            if(item.first>=target.size())return MMS_E_STALE;
            target[item.first].frame=item.second+effective;
        }
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
        if(auto r=drag->history->PrepareNative("Move timeline keys",change,transaction,
            plugins::SharedHistory::NativeIntent::ExplicitCommit))return r;
        if(!drag->IsCurrent())return MMS_E_STALE;
        drag->transaction=std::move(transaction);drag->preview.swap(target);state.dragOffset=effective;
        return MMS_OK;
    });
    if(result&&state.boundDrag==drag) {
        state.boundDrag.reset();state.dragOffset=0;
        // Keep ownership through release even if preparation fails.
    }
}
void FinishBoundDrag(MMDApp& app, State& state) noexcept {
    const auto drag = state.boundDrag;
    if (!drag || !drag->IsCurrent()) { AbortDrag(state); return; }
    const auto offset = state.dragOffset;
    drag->committing = offset && bool(drag->transaction);
    AbortDrag(state);
    if (!drag->committing) return;
    const auto result = drag->history->CommitNative(std::move(drag->transaction));
    drag->committing = false;
    if (result == MMS_OK) plugins::PublishBoundHistoryEffects(app, *drag->history,
        drag->history->LastPublicationEffects(), drag->history->LastPublicationRequiresPhysicsReset());
}
#endif
const std::vector<Key>& DragReadout(const State& state) noexcept {
#if !MMD_ORIGINAL_PROFILE
    if (state.boundDrag && !state.boundDrag->preview.empty()) return state.boundDrag->preview;
#endif
    return state.keys;
}
