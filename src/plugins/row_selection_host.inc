// Included in timeline_selection. Keep UI row marks independent of key selection.
struct RowSelectionService {
    using Selection = MmsRowSelectionV1;
    using Row = MmsTimelineRowV1;
    using Order = timeline_rows::detail::AccessoryOrder;
    static constexpr int fixed = timeline_rows::FixedRows;
    struct Entry {
        MmsObjectRef id;
        timeline_rows::detail::TrackOwner owner;
        uint8_t slot, rank;
        bool operator==(const Entry& b) const noexcept {
            return slot == b.slot && rank == b.rank && owner == b.owner && Same(id,b.id);
        }
    };
    struct State {
        std::array<uint8_t,fixed+Order::limit> marks{};
        int anchor = -1;
        uint8_t active = UINT8_MAX;
        bool operator==(const State& b) const noexcept {
            return marks == b.marks && anchor == b.anchor && active == b.active;
        }
    };
    MMDApp& app;
    const std::function<MmsResult()>& access;
    Selection view{};
    uint64_t generation = 0, serial = 0;
    State state;
    std::vector<Entry> entries, scratch;
    std::vector<MmsObjectRef> selected;

    MmsResult Read(Selection& out, const std::vector<MmsObjectRef>*& result) {
        if (auto r = access()) return r;
        if (app.SceneMutationInProgress() || app.sceneRecoveryPending || app.SelectionBoxDragging() ||
            app.PendingTimelineSelectionRow() != TimelineSelectionRow::None ||
            negative_frames::BoundDragActive(&app)) return MMS_E_BUSY;
        Selection now{Header<Selection>(),out.projectEpoch,app.SceneRevision()};
        now.modelSlot = app.CameraMode() ? UINT32_MAX : app.SelectedModelSlot();
        if (now.modelSlot != UINT32_MAX &&
            (now.modelSlot >= kModelSlotCount || !app.ModelSlot(now.modelSlot))) return MMS_E_NOT_READY;
        const auto* rows = timeline_rows::Current(&app);
        const bool published = rows && app.CameraMode();
        now.rowsRevision = rows ? rows->revision : 0;
        Order local;
        const auto& order = published ? timeline_rows::detail::published.order : local;
        if (published) {
            if (!order.Current(app)) return MMS_E_STALE;
        } else local.Capture(app);
        State live;
        live.active = app.SelectedAccessorySlot();
        for (int i = 0; i < fixed; ++i) {
            live.marks[i] = app.GlobalTrackSelected(static_cast<GlobalTimelineTrack>(i));
            if (live.marks[i]) now.globalRowMask |= 1u << i;
        }
        now.accessoryCount = uint32_t(order.count);
        scratch.clear();
        scratch.reserve(order.count);
        for (int i = 0; i < order.count; ++i) {
            const auto slot = order.slots[i];
            const auto* item = app.AccessorySlot(slot);
            if (!item || !app.AccessoryKeys(slot)) return MMS_E_STALE;
            if (published) {
                const int line = i - rows->listScroll;
                if (line >= 0 && line < int(timeline_rows::RowCount) &&
                    !timeline_rows::CurrentAccessory(app,*rows,line,slot)) return MMS_E_STALE;
            }
            const auto id = SceneObjectIdentity(item);
            scratch.push_back({id,timeline_rows::detail::AccessoryOwner(app,slot),slot,item->order});
            if (slot == live.active) now.activeAccessory = id;
            live.marks[fixed+i] = item->rowSelected;
            if (item->rowSelected) ++now.selectedCount;
        }
        now.anchor.kind = UINT32_MAX;
        if (published && app.selectionAnchor.mode == 1) {
            const int line = app.selectionAnchor.nameRow;
            if (line >= 0 && line < int(timeline_rows::RowCount)) {
                live.anchor = line < fixed ? line : line + rows->listScroll;
                if (live.anchor >= fixed + order.count) return MMS_E_STALE;
                now.anchor = line < fixed ? Row{{},uint32_t(line)} :
                    Row{scratch[live.anchor-fixed].id,MMS_TIMELINE_ACCESSORY};
            }
        }
        now.selectionRevision = view.selectionRevision;
        if (!view.selectionRevision || generation != app.SceneGeneration() || !(live == state) ||
            std::memcmp(&view,&now,sizeof(now)) || entries != scratch) {
            if (serial == UINT64_MAX) return MMS_E_MEMORY;
            // One object in two slots would make an identity-only command ambiguous.
            if (entries != scratch && scratch.size() > 1) {
                std::array<const void*,Order::limit> owners;
                for (size_t i = 0; i < scratch.size(); ++i) owners[i] = scratch[i].owner.object;
                auto end = owners.begin() + order.count;
                std::sort(owners.begin(),end,std::less<const void*>{});
                if (std::adjacent_find(owners.begin(),end) != end) return MMS_E_CONFLICT;
            }
            selected.reserve(now.selectedCount);
            selected.clear();
            for (int i = 0; i < order.count; ++i)
                if (live.marks[fixed+i]) selected.push_back(scratch[i].id);
            entries.swap(scratch);
            state = live;
            generation = app.SceneGeneration();
            view = now;
            view.selectionRevision = ++serial;
        }
        out = view;
        result = &selected;
        return MMS_OK;
    }
    MmsResult Observe(Selection& out, RowSelectionBaseline& baseline, bool& changed) {
        const std::vector<MmsObjectRef>* list = nullptr;
        if (auto r = Read(out,list)) return r;
        const auto& old = baseline.view;
        changed = false;
        if (old.selectionRevision == out.selectionRevision && baseline.generation == generation) return MMS_OK;
        changed = !old.selectionRevision || old.projectEpoch != out.projectEpoch || baseline.generation != generation ||
            old.modelSlot != out.modelSlot || old.globalRowMask != out.globalRowMask ||
            !Same(old.activeAccessory,out.activeAccessory) || old.anchor.kind != out.anchor.kind ||
            !Same(old.anchor.object,out.anchor.object) || baseline.selected.size() != list->size() ||
            (!list->empty() && std::memcmp(list->data(),baseline.selected.data(),list->size()*sizeof(MmsObjectRef)));
        if (changed) baseline.selected = *list;
        baseline.view = out;
        baseline.generation = generation;
        return MMS_OK;
    }
    MmsResult Check(const Selection& expected) {
        if (!view.selectionRevision || std::memcmp(&view,&expected,sizeof(view))) return MMS_E_STALE;
        Selection live = expected;
        const std::vector<MmsObjectRef>* list = nullptr;
        if (auto r = Read(live,list)) return r;
        if (live.selectionRevision != expected.selectionRevision) return MMS_E_STALE;
        if (!live.rowsRevision || live.modelSlot != UINT32_MAX) return MMS_E_NOT_READY;
        return OrdinaryPluginSceneEditReady(app,false,nullptr) ? MMS_OK : MMS_E_BUSY;
    }
    struct Change final : TimelineSelectionChange {
        RowSelectionService& service;
        Selection expected;
        State after;
        bool changed = false, activate = false;
        explicit Change(RowSelectionService& s) : service(s), expected(s.view), after(s.state) {}

        MmsResult Build(uint32_t op, const std::vector<Row>& request) {
            const auto& entries = service.entries;
            const bool range = op == MMS_SELECTION_EXTEND_ROWS || op == MMS_SELECTION_ADD_ROW_RANGE;
            if (range && after.anchor < 0) return MMS_E_NOT_READY;
            if (op == MMS_SELECTION_CLEAR || op == MMS_SELECTION_REPLACE || op == MMS_SELECTION_EXTEND_ROWS)
                after.marks.fill(0);
            const auto mark = [&](int i) {
                if (op == MMS_SELECTION_REMOVE) after.marks[i] = 0;
                else if (op == MMS_SELECTION_TOGGLE_ROW) after.marks[i] = !after.marks[i];
                else if (!after.marks[i]) after.marks[i] = 1;
            };
            if (request.size() == 1) {
                const auto& row = request.front();
                int target = int(row.kind);
                if (target == fixed) {
                    auto it = std::find_if(entries.begin(),entries.end(),[&](const Entry& e) {
                        return Same(e.id,row.object);
                    });
                    if (it == entries.end()) return MMS_E_STALE;
                    target += int(it-entries.begin());
                }
                if (range) {
                    const auto bounds = std::minmax(target,after.anchor);
                    for (int i = bounds.first; i <= bounds.second; ++i) mark(i);
                } else {
                    mark(target);
                    after.anchor = op == MMS_SELECTION_REMOVE ? -1 : target;
                    if (after.anchor >= fixed) {
                        const int line = target - timeline_rows::detail::published.view.listScroll;
                        if (line < fixed || line >= int(timeline_rows::RowCount)) after.anchor = -1;
                        if (after.marks[target]) after.active = entries[target-fixed].slot;
                    }
                }
            } else {
                after.anchor = -1;
                auto first = request.begin();
                while (first != request.end() && first->kind < fixed) mark(int((first++)->kind));
                size_t found = 0;
                if (first != request.end()) {
                    for (size_t i = 0; i < entries.size(); ++i) {
                        const auto& id = entries[i].id;
                        const auto it = std::lower_bound(first,request.end(),id.id,[](const Row& a, MmsId b) {
                            return std::tie(a.object.id.lo,a.object.id.hi) < std::tie(b.lo,b.hi);
                        });
                        if (it != request.end() && Same(it->object,id)) {
                            mark(fixed+int(i));
                            ++found;
                        }
                    }
                    if (found != size_t(request.end()-first)) return MMS_E_STALE;
                }
            }
            changed = !(service.state == after);
            activate = service.state.active != after.active;
            if (activate) {
                const auto& order = timeline_rows::detail::published.order;
                const auto rank = order.ranks[after.active];
                if (std::count(order.ranks.begin(),order.ranks.end(),rank) != 1) return MMS_E_CONFLICT;
            }
            return MMS_OK;
        }
        MmsResult Publish() override {
            // Query the edit before final validation. A control may dispatch
            // messages synchronously. No UI callback runs during Accept.
            if (activate) {
                const auto focus = GetFocus();
                if (focus && GetParent(focus) == service.app.MainWindow()) {
                    const int id = GetDlgCtrlID(focus);
                    if (id >= panel::kAccPosXEdit && id <= panel::kAccScaleYEdit &&
                        SendMessageW(focus,EM_GETMODIFY,0,0)) return MMS_E_BUSY;
                }
            }
            return service.Check(expected);
        }
        void Accept() noexcept override {
            if (!changed) return;
            auto& app = service.app;
            for (int i = 0; i < fixed; ++i)
                app.GlobalTrackSelected(static_cast<GlobalTimelineTrack>(i)) = after.marks[i];
            for (size_t i = 0; i < service.entries.size(); ++i)
                app.AccessorySlot(service.entries[i].slot)->rowSelected = after.marks[fixed+i];
            if (activate) app.SelectedAccessorySlot() = after.active;
            auto& anchor = app.selectionAnchor;
            if (after.anchor >= 0) {
                if (anchor.mode != 1) anchor = {};
                anchor.mode = 1;
                anchor.nameRow = after.anchor < fixed ? after.anchor :
                    after.anchor - timeline_rows::detail::published.view.listScroll;
            } else if (anchor.mode == 1) anchor.nameRow = -1;
            service.view.selectionRevision = 0;
            NotifyRowSelectionChanged(&app);
        }
        void Refresh() noexcept override {
            if (!changed) return;
            Boundary([&]() -> MmsResult {
                auto& app = service.app;
                if (app.MainWindow() && app.Renderer() && app.PanelDC()) RefreshRowSelectionUi(&app,activate);
                return MMS_OK;
            });
        }
    };
    MmsResult Prepare(const Selection& expected, uint32_t op, const std::vector<Row>& request,
                      std::unique_ptr<TimelineSelectionChange>& result) {
        if (auto r = Check(expected)) return r;
        auto change = std::make_unique<Change>(*this);
        if (auto r = change->Build(op,request)) return r;
        result = std::move(change);
        return MMS_OK;
    }
};
