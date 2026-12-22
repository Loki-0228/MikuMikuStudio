// Private signed timeline preview. Both storage halves share one exact offset
// and common transaction; no mouse sample writes live pools or private rings.
using DragTrack = std::tuple<unsigned char*, const void*, int, bool>;
DragTrack TrackOf(const Key& key) { return {key.model, key.identity, key.target, key.morph}; }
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
MmsResult CaptureSignedEnvironmentMove(MMDApp& app, const State& state, std::uint64_t budget,
    plugins::SignedEnvironmentMove& move) {
    for (const auto& key : state.keys) {
        if (!key.selected || key.model || !Current(app, key)) continue;
        if (key.target == int(Global::Camera)) {
            move.cameraTrack = true;
            continue;
        }
        if (const int slot = SignedAccessorySlot(app, key); slot >= 0) {
            move.accessories.try_emplace(unsigned(slot));
            continue;
        }
        const int track = SignedEnvironmentIndex(app, key);
        if (track < 0) return MMS_E_UNSUPPORTED;
        move.tracks[track] = true;
    }
    if (auto status = plugins::CaptureEnvironmentTimelineRows(app, move)) return status;
    constexpr auto cameraCost = sizeof(plugins::SignedCameraTimelineKey) + sizeof(int);
    constexpr auto environmentCost = sizeof(plugins::SignedEnvironmentTimelineKey) + sizeof(int);
    constexpr auto accessoryCost = sizeof(plugins::SignedAccessoryTimelineKey) + sizeof(int);
    for (const auto& track : move.accessories) {
        if (track.second.size() > budget / accessoryCost) return MMS_E_MEMORY;
        budget -= track.second.size() * accessoryCost;
    }
    if (move.cameraRows.size() > budget / cameraCost) return MMS_E_MEMORY;
    budget -= move.cameraRows.size() * cameraCost;
    for (const auto& rows : move.rows) {
        if (rows.size() > budget / environmentCost) return MMS_E_MEMORY;
        budget -= rows.size() * environmentCost;
    }
    using Mode = authoring::Mode;
    for (const auto& key : state.keys) {
        if (move.cameraTrack && !key.model && key.target == int(Global::Camera) && Current(app, key)) {
            if (budget < cameraCost) return MMS_E_MEMORY;
            budget -= cameraCost;
            const auto family = authoring::Family::Camera;
            if (key.zeroIncoming || key.zeroIncomingFrom ||
                (key.author && (key.author->FamilyKind() != family || key.author->Semantics() != Mode::Native)) ||
                !GlobalValid(key.values, key.target)) return MMS_E_UNSUPPORTED;
            if (!key.selected && !key.author) {
                // Fixed legacy rows constrain the move, and stay in their original encoding.
                move.cameraRows.push_back({key.frame, {}, {}, 0});
            } else {
                if (!key.author || !key.author->Native().cameraControlsPresent) return MMS_E_UNSUPPORTED;
                plugins::SignedCameraTimelineKey row{key.frame, {}, key.author->Native().cameraControls,
                    std::uint8_t(key.selected)};
                std::copy_n(key.values.begin(), row.values.size(), row.values.begin());
                if (key.selected && (!Integer(row.values[7], 0, 180) ||
                    std::any_of(row.values.begin(), row.values.begin() + 7,
                        [](double value) { return double(float(value)) != value; }) ||
                    std::any_of(key.values.begin() + row.values.size(), key.values.end(),
                        [](double value) { return value != 0; }) ||
                    std::any_of(row.controls.begin(), row.controls.end(),
                        [](std::uint8_t value) { return value > 127; }))) return MMS_E_UNSUPPORTED;
                move.cameraRows.push_back(row);
            }
            continue;
        }
        if (const int slot = SignedAccessorySlot(app, key); slot >= 0) {
            const auto track = move.accessories.find(unsigned(slot));
            if (track == move.accessories.end()) continue;
            if (budget < accessoryCost) return MMS_E_MEMORY;
            budget -= accessoryCost;
            // The native pool cannot represent authored handles or a legacy
            // linear transform. Keep such moves on the same-side planner.
            if (key.zeroIncoming || key.zeroIncomingFrom || !GlobalValid(key.values, key.target) ||
                (key.author && (key.author->FamilyKind() != authoring::Family::Accessory ||
                    key.author->Semantics() == Mode::Authored)) ||
                (key.selected && (!key.author || key.author->Semantics() != Mode::Native ||
                    std::any_of(key.values.begin(), key.values.begin() + 8, [](double x) { return double(float(x)) != x; }) ||
                    std::any_of(key.values.begin() + 12, key.values.end(), [](double x) { return x != 0; }))))
                return MMS_E_UNSUPPORTED;
            plugins::SignedAccessoryTimelineKey row{key.frame, {}, std::uint8_t(key.selected)};
            std::copy_n(key.values.begin(), row.values.size(), row.values.begin());
            track->second.push_back(row);
            continue;
        }
        const int track = SignedEnvironmentIndex(app, key);
        if (track < 0 || !move.tracks[track]) continue;
        const auto family = GlobalFamily(key.target);
        if (key.zeroIncoming || key.zeroIncomingFrom ||
            (key.author && (key.author->FamilyKind() != family || key.author->Semantics() == Mode::Authored)) ||
            (key.selected && (!key.author || key.author->Semantics() != Mode::Native)) ||
            !GlobalValid(key.values, key.target))
            return MMS_E_UNSUPPORTED;
        plugins::SignedEnvironmentTimelineKey row{key.frame, {}, std::uint8_t(key.selected)};
        const std::size_t valueCount = family == authoring::Family::Shadow ? 2 : row.values.size();
        if (key.selected && std::any_of(key.values.begin() + valueCount, key.values.end(),
            [](double value) { return value != 0; })) return MMS_E_UNSUPPORTED;
        std::copy_n(key.values.begin(), valueCount, row.values.begin());
        // Discrete fields keep their integral precision, including 32-bit noise.
        const unsigned firstFloat = family == authoring::Family::Shadow ? 1 : 0;
        const unsigned endFloat = family == authoring::Family::Gravity ? 4 :
            family == authoring::Family::Shadow ? 2 : 6;
        for (unsigned lane = firstFloat; lane < endFloat; ++lane)
            if (double(float(row.values[lane])) != row.values[lane]) return MMS_E_UNSUPPORTED;
        if (budget < environmentCost) return MMS_E_MEMORY;
        budget -= environmentCost;
        move.rows[track].push_back(row);
    }
    const auto constrain = [&](auto& rows) -> MmsResult {
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            if (i && rows[i - 1].frame == row.frame) return MMS_E_ARGUMENT;
            if (!row.selected) continue;
            const std::int64_t frame = row.frame;
            move.minOffset = (std::max)(move.minOffset, std::int64_t(frame_limits::minimum) - frame);
            move.maxOffset = (std::min)(move.maxOffset, std::int64_t(frame_limits::maximum) - frame);
            if (i && !rows[i - 1].selected)
                move.minOffset = (std::max)(move.minOffset, std::int64_t(rows[i - 1].frame) + 1 - frame);
            if (i + 1 < rows.size() && !rows[i + 1].selected)
                move.maxOffset = (std::min)(move.maxOffset, std::int64_t(rows[i + 1].frame) - 1 - frame);
            move.zeroOffsets.push_back(-row.frame);
        }
        return MMS_OK;
    };
    if (auto status = constrain(move.cameraRows)) return status;
    for (auto& track : move.accessories)
        if (auto status = constrain(track.second)) return status;
    for (auto& rows : move.rows)
        if (auto status = constrain(rows)) return status;
    if (move.zeroOffsets.empty()) return MMS_E_UNSUPPORTED;
    std::sort(move.zeroOffsets.begin(), move.zeroOffsets.end());
    move.zeroOffsets.erase(std::unique(move.zeroOffsets.begin(), move.zeroOffsets.end()), move.zeroOffsets.end());
    return MMS_OK;
}

// The press snapshot has already validated the linked lists. Each selected
// run must stay between its two stationary neighbours. Intersect the ranges
// across all rows and both signs, keeping the native root fixed even if marked.
bool CacheModelDragRange(MMDApp& app, State& state, std::size_t minimumBatch) {
    const auto* model = app.SelectedModel();
    if (!model) return false;
    const auto& record = *mdl::Mdl(model);
    auto low = state.dragMin, high = state.dragMax;
    std::size_t count = state.dragging.size();
    const auto constrain = [&](const auto* keys, std::size_t capacity, unsigned roots, auto authored) {
        if (!keys || capacity < roots) return roots == 0;
        for (unsigned row = 0; row < roots; ++row) {
            const auto start = count;
            auto previous = row;
            for (auto i = keys[row].next; i; i = keys[i].next) {
                if (i < roots || i >= capacity || keys[i].frame <= keys[previous].frame) return false;
                const auto& key = keys[i];
                if (key.allocated) {
                    ++count;
                    const std::int64_t frame = key.frame;
                    if (previous == row || !keys[previous].allocated)
                        low = std::max(low, std::int64_t(keys[previous].frame) + 1 - frame);
                    if (key.next >= capacity) return false;
                    if (!key.next || !keys[key.next].allocated) {
                        const auto last = key.next ? std::int64_t(keys[key.next].frame) - 1 : frame_limits::maximum;
                        high = std::min(high, last - frame);
                    }
                }
                previous = i;
            }
            // A curve may have additional stationary points between native keys.
            if (start != count && authored(row)) return false;
        }
        return true;
    };
    if (!constrain(record.boneKeys, mdl::BoneKeyCapacity(record.boneKeys), record.boneCount,
            [&](unsigned row) { return bone_curve::HasAuthoredTrack(model, int(row)); }) ||
        !constrain(record.morphKeys, mdl::MorphKeyCapacity(record.morphKeys), record.morphCount,
            [&](unsigned row) { return morph_curve::HasCurve(model, int(row)); }) ||
        (record.displayKeys && !constrain(record.displayKeys, mdl::KeyPoolCapacity(record.displayKeys), 1,
            [](unsigned) { return false; })) ||
        count < minimumBatch || low > 0 || high < 0) return false;
    if (!state.dragging.empty())
        for (const auto& key : state.keys)
            if (key.model == model && key.author && key.author->Semantics() == authoring::Mode::Authored)
                return false;
    state.dragMin = low;
    state.dragMax = high;
    return true;
}

struct BoundDrag final : MoveGesture {
    MMDApp* app = nullptr;
    bool committing = false;
    bool ordinary = false;
    bool deferred = false;
    bool pluginGesture = false;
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
    std::optional<plugins::SignedEnvironmentMove> environmentMove;
    const plugins::SignedEnvironmentMove* EnvironmentMove() const noexcept override {
        return environmentMove ? &*environmentMove : nullptr;
    }
    bool ContextCurrent(MMDApp& app, const State& state, bool afterCapture = false) const noexcept {
        uint64_t current = 0;
        const auto held = GetCapture();
        if (TimelineMoveHistory(app) != history || plugins::BoundNativePoseGeneration(&app) != binding ||
            app.SceneGeneration() != scene || app.SceneRevision() != revision || app.CurrentFrame() != frame ||
            (app.CameraMode() != 0) != camera || (!camera && app.SelectedModelSlot() != slot) ||
            (held != capture && !(afterCapture && pluginGesture && capture == app.MainWindow() && !held)) ||
            history->NativeEpoch() != epoch || history->Revision(current) != MMS_OK || current != journalRevision ||
            state.lifetime != lifetime || keyRevision != state.keysGeneration) return false;
        return true;
    }
    bool Current(MMDApp& app, const State& state) const noexcept {
        if (!ContextCurrent(app, state) || !nativeSource || !nativeSource->IsCurrent() ||
            !SameKeys(state.keys, before)) return false;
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
MmsResult BeginBoundDrag(MMDApp& app, State& state, bool lockedGesture = false) noexcept {
    auto* history = TimelineMoveHistory(app);
    if (!history) return MMS_E_NOT_READY;
    state.boundDragOwned = true;
    const auto result = plugins::Boundary([&]() -> MmsResult {
        if (!DeletionSelectionPoolsReady(app)) return MMS_E_NOT_READY;

        if (!DragReady(app)) return MMS_E_NOT_READY;
        if (auto r = history->CheckNativeEdit()) return r;
        const auto bytes = detail::RetainedKeyBytes(state.keys);
        if (bytes > (std::min<uint64_t>)(history->MaxBytes(), 64ull * 1024 * 1024) / 3) return MMS_E_MEMORY;
        auto next = std::make_shared<BoundDrag>(); next->history = history; next->app = &app;
        next->ordinary = !plugins::BoundNativePoseHistory(&app);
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
        if (next->camera) {
            plugins::SignedEnvironmentMove move;
            const auto status = CaptureSignedEnvironmentMove(app, state, allowance, move);
            if (status == MMS_OK) next->environmentMove.emplace(std::move(move));
            else if (status != MMS_E_UNSUPPORTED) return status;
        }
        if (!next->Current(app, state)) return MMS_E_STALE;
        // A captured ABI gesture excludes concurrent journal edits. Once
        // every stationary boundary is known, MOVE needs only the common
        // offset. Compile and validate the full transaction once on release.
        // Author-only points or unsupported tracks still use exact planning.
        next->pluginGesture = lockedGesture;
        next->deferred = next->camera
            ? lockedGesture && next->environmentMove.has_value()
            : (lockedGesture || next->ordinary) && CacheModelDragRange(app, state, lockedGesture ? 1 : 256);
        state.boundDrag = std::move(next); return MMS_OK;
    });
    // Refusal owns the gesture too: never fall back to unjournaled writes.
    if (result) state.boundDragOwned = true;
    return result;
}
MmsResult SampleBoundDrag(MMDApp& app, State& state, int offset, bool release = false) noexcept {
    const auto drag = state.boundDrag;
    const auto result = plugins::Boundary([&]() -> MmsResult {
        if (!drag) return MMS_E_STALE;
        // The deferred preview changes one display offset only. Revalidate
        // every source byte before planning at release and again at commit.
        if (drag->deferred && !release && !drag->pluginGesture) {
            if (!DragReady(app) || !drag->ContextCurrent(app, state)) return MMS_E_STALE;
        } else if (!drag->IsCurrent()) return MMS_E_STALE;
        if (auto r = drag->history->CheckNativeEdit()) return r;
        const auto* environment = drag->EnvironmentMove();
        int effective = int(std::clamp(std::int64_t(offset), environment ? environment->minOffset : state.dragMin,
            environment ? environment->maxOffset : state.dragMax));
        // Frame zero is fixed. Skip offsets that put a selected key on it
        // without treating the whole range beyond that offset as invalid.
        if (environment) effective = SkipFixedRoot(environment->zeroOffsets, effective);
        if (drag->deferred && !release) {
            state.dragOffset = effective;
            return MMS_OK;
        }
        if (!release && effective == state.dragOffset) return MMS_OK;
        std::shared_ptr<plugins::HistoryChange> change;
        const auto plan=[&](int value){return plugins::PlanSignedGestureKeyMove(app,*drag->history,value,change);};
        auto planned=effective?plan(effective):MMS_OK;
        if(planned==MMS_E_ARGUMENT && !environment && !release) {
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
        std::vector<Key> target;
        if (!release) {
            target=drag->before;
            for(const auto& item:state.dragging) {
                if(item.first>=target.size())return MMS_E_STALE;
                target[item.first].frame=item.second+effective;
            }
        }
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
        const auto label = drag->ordinary
            ? (drag->camera ? plugins::kMoveGlobalTimelineHistoryLabel : plugins::kMoveModelTimelineHistoryLabel)
            : "Move timeline keys";
        if(auto r=drag->history->PrepareNative(label,change,transaction,
            plugins::SharedHistory::NativeIntent::ExplicitCommit))return r;
        if(!drag->IsCurrent())return MMS_E_STALE;
        drag->transaction=std::move(transaction);drag->preview.swap(target);state.dragOffset=effective;
        return MMS_OK;
    });
    if(result&&state.boundDrag==drag&&(!drag||!drag->pluginGesture)) {
        state.boundDrag.reset();state.dragOffset=0;
        // Keep ownership through release even if preparation fails.
    }
    return result;
}
MmsResult FinishBoundDrag(MMDApp& app, State& state) noexcept {
    const auto drag = state.boundDrag;
    // Keep the original press guard and capture alive through exact planning.
    // Refuse the entire gesture if the displayed offset can no longer commit.
    if (drag && drag->deferred && state.dragOffset) {
        if (const auto r = SampleBoundDrag(app, state, state.dragOffset, true)) {
            AbortDrag(state);
            return r;
        }
    }
    if (!drag || !drag->IsCurrent()) { AbortDrag(state); return MMS_E_STALE; }
    const auto offset = state.dragOffset;
    drag->committing = offset && bool(drag->transaction);
    AbortDrag(state);
    if (!drag->committing) return offset ? MMS_E_NOT_READY : MMS_OK;
    const auto result = drag->history->CommitNative(std::move(drag->transaction));
    drag->committing = false;
    if (result == MMS_OK) {
        if (drag->ordinary) plugins::DiscardOrdinaryTimelineRedo(app, drag->camera ? -1 : int(drag->slot));
        plugins::PublishBoundHistoryEffects(app, *drag->history,
            drag->history->LastPublicationEffects(), drag->history->LastPublicationRequiresPhysicsReset());
    }
    return result;
}
#endif
const std::vector<Key>& DragReadout(const State& state) noexcept {
#if !MMD_ORIGINAL_PROFILE
    if (state.boundDrag && !state.boundDrag->preview.empty()) return state.boundDrag->preview;
#endif
    return state.keys;
}
std::int64_t DragReadoutFrame(const State& state, const Key& key) noexcept {
#if !MMD_ORIGINAL_PROFILE
    if (state.boundDrag && state.boundDrag->deferred && key.selected)
        return std::int64_t(key.frame) + state.dragOffset;
#endif
    return key.frame;
}
