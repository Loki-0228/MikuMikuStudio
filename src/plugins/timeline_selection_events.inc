// Included in Manager::Impl. All state is owned by the UI thread. A history
// signal may only mark work and post a wake, never inspect or call a plugin.
    template<uint32_t Kind, class Snapshot, class Baseline>
    struct SelectionObservers {
        static constexpr uint64_t mask = 1ull << Kind;
        Baseline baseline;
        uint64_t publication = 0;
        size_t listeners = 0;
    };
    SelectionObservers<MMS_EVENT_TIMELINE_SELECTION_CHANGED, MmsTimelineSelectionV1, TimelineSelectionBaseline> keySelection;
    SelectionObservers<MMS_EVENT_MODEL_SELECTION_CHANGED, MmsModelSelectionV1, ModelSelectionBaseline> modelSelection;
    SelectionObservers<MMS_EVENT_ROW_SELECTION_CHANGED, MmsRowSelectionV1, RowSelectionBaseline> rowSelection;
    uint64_t selectionDirty = 0;
    bool selectionPosted = false, selectionTimer = false, observingSelection = false;

    uint64_t SelectionMask(const Instance& i) {
        if (!registry.Input().CanObserveSelection()) return 0;
        return ((i.ui.selectionReadAllowed || i.ui.selectionEditAllowed) ? kTimelineSelectionMask : 0) |
               ((i.ui.membersReadAllowed || i.ui.membersEditAllowed) ? (kModelSelectionMask | kRowSelectionMask) : 0);
    }
    void PostSelection() noexcept {
        if (selectionDirty && !selectionPosted && !observingSelection && !closing)
            selectionPosted = PostMessageW(wake, kSelectionDrain, 0, 0) != FALSE;
    }
    void MarkSelectionDirty(uint64_t mask = kSelectionEventMask) noexcept {
        if (closing) return;
        if (!keySelection.listeners) mask &= ~kTimelineSelectionMask;
        if (!modelSelection.listeners) mask &= ~kModelSelectionMask;
        if (!rowSelection.listeners) mask &= ~kRowSelectionMask;
        if (!mask) return;
        selectionDirty |= mask;
        PostSelection();
    }
    void RetrySelectionPost() noexcept {
        if (selectionDirty && !selectionPosted && !selectionTimer && !observingSelection && !closing)
            selectionTimer = SetTimer(wake, kSelectionRetry, 32, nullptr) != 0;
    }
    void RetireSubscription(EventSub& sub) noexcept {
        sub.active = false;
        const auto retire = [&](auto& stream) {
            if (!(sub.eventMask & stream.mask) || --stream.listeners) return;
            selectionDirty &= ~stream.mask;
            stream = {};
        };
        retire(keySelection);
        retire(modelSelection);
        retire(rowSelection);
        if (!selectionDirty && selectionTimer) {
            KillTimer(wake, kSelectionRetry);
            selectionTimer = false;
        }
    }
    bool SelectionBoundary() {
        auto& input = registry.Input();
        return !closing && !active && !draining && !sending && !notifyingEdit && !editCallOwner &&
            !physics_solver::Busy() && !render.InCallback() && !registry.InCallback() && !input.Busy() &&
            !input.Completing() && !input.TimelineEditing() && !input.CurveEditing() && !input.DisplayEditing() &&
            !storage.InCallback() && !storage.Prepared() &&
            (!edits || (!edits->InCallback() && !edits->HasPending())) && (!refreshGuard || refreshGuard());
    }
    template<uint32_t Kind, class Snapshot, class Baseline>
    MmsResult PublishSelection(SelectionObservers<Kind, Snapshot, Baseline>& stream) {
        if (!SelectionBoundary()) return MMS_E_BUSY;
        Snapshot snapshot{};
        bool changed = false;
        auto& input = registry.Input();
        if constexpr (Kind == MMS_EVENT_MODEL_SELECTION_CHANGED) {
            if (auto r = input.ObserveModelSelection(snapshot, stream.baseline, changed)) return r;
        } else if constexpr (Kind == MMS_EVENT_ROW_SELECTION_CHANGED) {
            if (auto r = input.ObserveRowSelection(snapshot, stream.baseline, changed)) return r;
        } else {
            if (auto r = input.ObserveSelection(snapshot, stream.baseline, changed)) return r;
        }
        if (!stream.publication || changed) ++stream.publication;
        if (!SelectionBoundary() || snapshot.projectEpoch != registry.Refresh().ProjectEpoch()) return MMS_E_STALE;

        // A callback may unsubscribe itself or its neighbour, subscribe a new
        // listener or pump a nested native change. Never retain map iterators
        // across that call or advance the cursors of listeners not reached.
        const auto limit = nextEventSub;
        uint64_t eventSequence = 0;
        for (MmsHandle cursor = 0; !(selectionDirty & stream.mask) && stream.listeners;) {
            const auto it = eventSubs.upper_bound(cursor);
            if (it == eventSubs.end() || it->first >= limit) break;
            const auto sub = it->second;
            cursor = it->first;
            if (!(sub->eventMask & stream.mask) || !sub->active) continue;
            auto& observed = Kind == MMS_EVENT_ROW_SELECTION_CHANGED ? sub->observedRowSelection :
                Kind == MMS_EVENT_MODEL_SELECTION_CHANGED ? sub->observedModelSelection : sub->observedSelection;
            if (observed == stream.publication) continue;
            auto& i = *sub->owner;
            if (i.stopping || i.ui.stopping || !(SelectionMask(i) & stream.mask)) continue;
            if (!i.started || !i.ui.inputActive || !SelectionBoundary()) return MMS_E_BUSY;
            if (!eventSequence) eventSequence = sequence++;
            auto copy = snapshot;
            MmsEventV1 event{Header<MmsEventV1>(), Kind, 1, eventSequence, {}, {&copy, sizeof(copy)}};
            if constexpr (Kind == MMS_EVENT_MODEL_SELECTION_CHANGED) event.object = snapshot.object;
            observed = stream.publication;
            ++active;
            auto result = Boundary([&] { sub->onEvent(sub->context, &event); return MMS_OK; });
            --active;
            ++sub->delivered;
            sub->lastSequence = eventSequence;
            if (result) try { Write(i.ui.id + ": selection callback failed"); } catch (...) {}
        }
        return MMS_OK;
    }
    void DrainSelection(bool posted) noexcept {
        if (posted) selectionPosted = false;
        if (selectionTimer) KillTimer(wake, kSelectionRetry);
        selectionTimer = false;
        if (closing || observingSelection || !selectionDirty) return;
        observingSelection = true;
        const auto pending = std::exchange(selectionDirty, 0);
        uint64_t retry = 0;
        UINT delay = 250;
        const auto dispatch = [&](auto& stream) {
            // A prior callback may already have invalidated this snapshot
            // or replaced the subscription. Leave it for the next boundary.
            if (!(pending & stream.mask) || !stream.listeners || (selectionDirty & stream.mask)) return;
            const auto result = Boundary([&] { return PublishSelection(stream); });
            if (result == MMS_E_BUSY || result == MMS_E_STALE || result == MMS_E_NOT_READY ||
                result == MMS_E_MEMORY) {
                retry |= stream.mask;
                if (result == MMS_E_BUSY) delay = 32;
            } else if (result) {
                // A broken key pool need not stall independent row selections.
                try { Write("Selection unavailable, waiting for an editor change"); } catch (...) {}
            }
        };
        dispatch(keySelection);
        dispatch(modelSelection);
        dispatch(rowSelection);
        observingSelection = false;
        if (closing) return;
        if (!keySelection.listeners) retry &= ~kTimelineSelectionMask;
        if (!modelSelection.listeners) retry &= ~kModelSelectionMask;
        if (!rowSelection.listeners) retry &= ~kRowSelectionMask;
        if (selectionDirty) {
            selectionDirty |= retry;
            PostSelection();
            RetrySelectionPost();
        } else if (retry) {
            selectionDirty = retry;
            selectionTimer = SetTimer(wake, kSelectionRetry, delay, nullptr) != 0;
        }
    }
