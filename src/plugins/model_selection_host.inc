// Included in timeline_selection. Name-column marks and key selections
// have independent versions. They share the direct command publication gate.
class ModelMemberService {
    using Member = MmsModelMemberV1;
    using Members = std::vector<Member>;
    using Selection = MmsModelSelectionV1;
    using Layout = timeline_rows::detail::ModelTrackLayout;
    struct State {
        std::vector<uint8_t> bones, morphs;
        std::array<int32_t,4> panels{};
        int active = -1;
        uint8_t display = 0;

        void Capture(const mdl::ModelRecord& model, uint32_t faces) {
            active = model.selectedBone;
            std::copy_n(model.selectedMorphs,panels.size(),panels.begin());
            display = model.displayKeyframesPresent;
            bones.resize(model.boneCount);
            if (!bones.empty()) std::memcpy(bones.data(), model.boneSelection, bones.size());
            morphs.resize(faces);
            for (uint32_t i = 0; i < faces; ++i) morphs[i] = model.displayFrames[i].selected;
        }
        bool Matches(const mdl::ModelRecord& model) const noexcept {
            if (active != model.selectedBone || display != model.displayKeyframesPresent ||
                !std::equal(panels.begin(),panels.end(),model.selectedMorphs) ||
                bones.size() != model.boneCount ||
                (!bones.empty() && std::memcmp(bones.data(),model.boneSelection,bones.size()))) return false;
            for (size_t i = 0; i < morphs.size(); ++i)
                if (morphs[i] != model.displayFrames[i].selected) return false;
            return true;
        }
        void Store(mdl::ModelRecord& model) const noexcept {
            if (!bones.empty()) std::memcpy(model.boneSelection,bones.data(),bones.size());
            for (size_t i = 0; i < morphs.size(); ++i) model.displayFrames[i].selected = morphs[i];
            model.displayKeyframesPresent = display;
            model.selectedBone = active;
            std::copy(panels.begin(),panels.end(),model.selectedMorphs);
        }
        void Export(const Layout& layout, Members& result) const {
            result.clear();
            for (uint32_t i = 0; i < bones.size(); ++i)
                if (bones[i]) result.push_back({MMS_TIMELINE_BONE,i,UINT32_MAX});
            for (uint32_t i = 0; i < morphs.size(); ++i) {
                const auto track = layout.groups + i;
                if (morphs[i]) result.push_back({MMS_TIMELINE_MORPH,layout.tracks[track].index,track});
            }
            if (display) result.push_back({MMS_TIMELINE_DISPLAY,UINT32_MAX,UINT32_MAX});
        }
    };
    struct Source {
        Selection view{};
        uint64_t generation = 0;
        const mdl::ModelRecord* owner = nullptr;
        const void* boneMarks = nullptr;
        const void* faceMarks = nullptr;
        const mdl::MorphRecord* morphTable = nullptr;
        std::shared_ptr<const Layout> layout;

        // Only the currently owned typed model is dereferenced. An old
        // address alone cannot validate a reused slot or a replaced model.
        mdl::ModelRecord* Current(MMDApp& app) const {
            if (!owner || app.CameraMode() || app.SelectedModelSlot() != view.modelSlot ||
                app.SceneGeneration() != generation || app.SceneRevision() != view.sceneRevision ||
                app.SceneMutationInProgress() || app.sceneRecoveryPending) return nullptr;
            auto* live = mdl::Mdl(app.ModelSlot(view.modelSlot));
            MmsObjectRef object{};
            if (owner != live || !FindSceneObjectIdentity(live,object) || !Same(object,view.object) ||
                live->boneSelection != boneMarks || live->displayFrames != faceMarks ||
                live->morphs != morphTable) return nullptr;
            const auto* rows = timeline_rows::Current(&app);
            if (!rows || rows->revision != view.rowsRevision || !layout ||
                layout != timeline_rows::detail::published.layout || !layout->Matches(*live)) return nullptr;
            for (uint32_t i = 0; i < kModelSlotCount; ++i) {
                if (i == view.modelSlot || !app.ModelSlot(i)) continue;
                const auto* other = mdl::Mdl(app.ModelSlot(i));
                if (live == other || (boneMarks && boneMarks == other->boneSelection) ||
                    (faceMarks && faceMarks == other->displayFrames)) return nullptr;
            }
            return live;
        }
    };
    MMDApp& app;
    const std::function<MmsResult()>& access;
    Source source;
    State marks;
    Members selected;
    uint64_t serial = 0;

    MmsResult Ready() const {
        if (auto r = access()) return r;
        if (app.SceneMutationInProgress() || app.sceneRecoveryPending || app.SelectionBoxDragging() ||
            app.PendingTimelineSelectionRow() != TimelineSelectionRow::None ||
            negative_frames::BoundDragActive(&app)) return MMS_E_BUSY;
        return MMS_OK;
    }
    struct Change final : TimelineSelectionChange {
        ModelMemberService& service;
        Source from;
        State before, after;
        int lane = -1;
        bool changed = false, published = false, accepted = false, panelOnly = false;
        explicit Change(ModelMemberService& s) : service(s), from(s.source), before(s.marks), after(before) {}
        MmsResult Build(uint32_t op, const Members& request) {
            const auto& layout = *from.layout;
            panelOnly = op == MMS_SELECTION_SET_MORPH_PANEL;
            if (op == MMS_SELECTION_ACTIVATE_MORPH || panelOnly) {
                if (request.size()!=1 || request.front().kind!=MMS_TIMELINE_MORPH) return MMS_E_ARGUMENT;
                const auto index = request.front().index;
                if (!from.morphTable || index >= layout.morphs || index > INT32_MAX) return MMS_E_NOT_FOUND;
                lane = int(from.morphTable[index].panel) - 1;
                if (lane < 0 || lane >= 4) return MMS_E_UNSUPPORTED;
                after.panels[lane] = int32_t(index);
                if (panelOnly) {
                    changed = after.panels != before.panels;
                    return MMS_OK;
                }
            }
            // Keep repeated morph occurrences addressable separately. A
            // wildcard expands once over source order, including hidden rows.
            std::fill(after.bones.begin(),after.bones.end(),0);
            std::fill(after.morphs.begin(),after.morphs.end(),0);
            after.display = 0;
            std::vector<uint8_t> all;
            size_t remaining = 0;
            for (const auto& item : request) {
                if (item.kind == MMS_TIMELINE_BONE) {
                    if (item.index >= after.bones.size()) return MMS_E_NOT_FOUND;
                    after.bones[item.index] = 1;
                } else if (item.kind == MMS_TIMELINE_DISPLAY) {
                    if (layout.groups < 2) return MMS_E_NOT_FOUND;
                    after.display = 1;
                } else if (item.kind == MMS_TIMELINE_MORPH) {
                    if (item.index >= layout.morphs) return MMS_E_NOT_FOUND;
                    if (item.track == UINT32_MAX) {
                        if (all.empty()) all.resize(layout.morphs);
                        all[item.index] = 1;
                        ++remaining;
                    } else {
                        if (item.track < layout.groups || item.track - layout.groups >= layout.faces ||
                            layout.tracks[item.track].index != item.index) return MMS_E_NOT_FOUND;
                        after.morphs[item.track - layout.groups] = 1;
                    }
                } else return MMS_E_ARGUMENT;
            }
            const auto apply = [&](uint8_t old, bool included) -> uint8_t {
                if (op == MMS_SELECTION_REMOVE) return included ? 0 : old;
                if (included) return old ? old : 1;
                return op == MMS_SELECTION_ADD ? old : 0;
            };
            for (size_t i = 0; i < after.morphs.size(); ++i) {
                if (!all.empty()) {
                    auto& flag = all[layout.tracks[layout.groups + i].index];
                    if (flag == 1) { --remaining; flag = 2; }
                    if (flag) after.morphs[i] = 1;
                }
                after.morphs[i] = apply(before.morphs[i],after.morphs[i] != 0);
            }
            if (remaining) return MMS_E_NOT_FOUND;
            for (size_t i = 0; i < after.bones.size(); ++i)
                after.bones[i] = apply(before.bones[i],after.bones[i] != 0);
            after.display = apply(before.display,after.display != 0);
            changed = after.bones != before.bones || after.morphs != before.morphs ||
                      after.display != before.display || after.panels != before.panels;
            if (changed && (after.active < 0 || size_t(after.active) >= after.bones.size() || !after.bones[after.active])) {
                const auto it = std::find_if(after.bones.begin(),after.bones.end(),[](auto b) { return b != 0; });
                after.active = it == after.bones.end() ? -1 : int(it - after.bones.begin());
            }
            return MMS_OK;
        }
        MmsResult Publish() override {
            if (published || accepted) return MMS_E_CONFLICT;
            if (auto r = service.Ready()) return r;
            if (!OrdinaryPluginSceneEditReady(service.app,false,nullptr)) return MMS_E_BUSY;
            // A previous target's unfinished numeric draft must not follow
            // the panel switch. Check it before the final source validation.
            if (lane >= 0 && after.panels != before.panels && service.app.MainWindow()) {
                auto edit = GetDlgItem(service.app.MainWindow(),panel::kMorphEdit0 + lane * 5);
                if (edit && SendMessageW(edit,EM_GETMODIFY,0,0)) return MMS_E_BUSY;
            }
            auto* model = from.Current(service.app);
            if (!model || service.source.view.selectionRevision != from.view.selectionRevision ||
                !before.Matches(*model)) return MMS_E_STALE;
            if (lane >= 0 && int(model->morphs[after.panels[lane]].panel) != lane + 1) return MMS_E_STALE;
            if (changed) {
                if (panelOnly) model->selectedMorphs[lane] = after.panels[lane];
                else after.Store(*model);
            }
            published = true;
            return MMS_OK;
        }
        void Accept() noexcept override {
            if (!published || accepted) return;
            accepted = true;
            if (!changed) return;
            service.source.view.selectionRevision = 0;
            auto& app = service.app;
            if (panelOnly) {
                PublishMorphPanelChange(&app,unsigned(lane));
                return;
            }
            if (after.active < 0 && before.active >= 0) RememberBoneFocus(from.owner,before.active);
            if (app.selectionAnchor.mode == 0) app.selectionAnchor.nameRow = -1;
            NotifyModelSelectionChanged(&app);
        }
        void Refresh() noexcept override {
            if (!changed || !accepted) return;
            Boundary([&]() -> MmsResult {
                auto& app = service.app;
                if (app.MainWindow() && app.Renderer() && app.PanelDC())
                    RefreshModelMemberUi(&app, before.active != after.active, lane, panelOnly);
                return MMS_OK;
            });
        }
        ~Change() override {
            if (!published || accepted || !changed) return;
            Boundary([&]() -> MmsResult {
                auto* model = from.Current(service.app);
                if (model && after.Matches(*model)) {
                    if (panelOnly) model->selectedMorphs[lane] = before.panels[lane];
                    else before.Store(*model);
                }
                return MMS_OK;
            });
        }
    };
    struct GroupChange final : TimelineSelectionChange {
        ModelMemberService& service;
        Source from;
        State marksBefore;
        const void* groupTable = nullptr;
        std::vector<uint8_t> before, after;
        bool changed = false, published = false, accepted = false;

        GroupChange(ModelMemberService& s, const mdl::ModelRecord& model)
            : service(s), from(s.source), marksBefore(s.marks), groupTable(model.groupNames) {
            const auto count = from.layout->groups;
            const auto* names = static_cast<const mdl::DisplayGroup*>(model.groupNames);
            before.resize(count);
            for (uint32_t i = 0; i < count; ++i) before[i] = names[i].flags;
            after = before;
        }
        static bool MatchesFlags(const mdl::ModelRecord& model, const std::vector<uint8_t>& expected) noexcept {
            if (mdl::DisplayGroupCount(model) != expected.size() || (!expected.empty() && !model.groupNames))
                return false;
            const auto* names = static_cast<const mdl::DisplayGroup*>(model.groupNames);
            for (size_t i = 0; i < expected.size(); ++i)
                if (names[i].flags != expected[i]) return false;
            return true;
        }
        static void StoreFlags(mdl::ModelRecord& model, const std::vector<uint8_t>& values) noexcept {
            auto* names = static_cast<mdl::DisplayGroup*>(model.groupNames);
            for (size_t i = 2; i < values.size(); ++i) names[i].flags = values[i];
        }
        MmsResult Build(const MmsModelGroupStateV1* items, uint32_t count) {
            if (!items || !count) return MMS_E_ARGUMENT;
            std::vector<MmsModelGroupStateV1> sorted(items, items + count);
            for (const auto& item : sorted)
                if (item.group < 2 || item.expanded > 1) return MMS_E_ARGUMENT;
            if (count > 1) {
                std::sort(sorted.begin(), sorted.end(),
                          [](const auto& a, const auto& b) { return a.group < b.group; });
                for (size_t i = 1; i < sorted.size(); ++i)
                    if (sorted[i - 1].group == sorted[i].group) return MMS_E_ARGUMENT;
            }
            for (const auto& item : sorted) {
                if (item.group >= after.size()) return MMS_E_NOT_FOUND;
                if ((before[item.group] != 0) != (item.expanded != 0)) {
                    after[item.group] = uint8_t(item.expanded);
                    changed = true;
                }
            }
            return MMS_OK;
        }
        MmsResult Publish() override {
            if (published || accepted) return MMS_E_CONFLICT;
            if (auto r = service.Ready()) return r;
            if (!OrdinaryPluginSceneEditReady(service.app, false, nullptr)) return MMS_E_BUSY;
            auto* model = from.Current(service.app);
            if (!model || model->groupNames != groupTable ||
                service.source.view.selectionRevision != from.view.selectionRevision ||
                !marksBefore.Matches(*model) || !MatchesFlags(*model, before))
                return MMS_E_STALE;
            if (changed) StoreFlags(*model, after);
            published = true;
            return MMS_OK;
        }
        void Accept() noexcept override {
            if (!published || accepted) return;
            accepted = true;
            if (!changed) return;
            service.source.view.selectionRevision = 0;
            InvalidateTimelineSnapshot(&service.app);
        }
        void Refresh() noexcept override {
            if (!changed || !accepted) return;
            Boundary([&]() -> MmsResult {
                auto& app = service.app;
                if (app.MainWindow() && app.Renderer() && app.PanelDC()) {
                    bake::ScopedUiInputGate input;
                    PostLanguageSweep(&app);
                    PostLanguageSweep2(&app);
                }
                return MMS_OK;
            });
        }
        ~GroupChange() override {
            if (!published || accepted || !changed) return;
            Boundary([&]() -> MmsResult {
                auto* model = service.app.CameraMode() || service.app.SelectedModelSlot() != from.view.modelSlot
                    ? nullptr : mdl::Mdl(service.app.ModelSlot(from.view.modelSlot));
                MmsObjectRef object{};
                if (model && model == from.owner && model->groupNames == groupTable &&
                    FindSceneObjectIdentity(model, object) && Same(object, from.view.object) &&
                    MatchesFlags(*model, after))
                    StoreFlags(*model, before);
                return MMS_OK;
            });
        }
    };
public:
    ModelMemberService(MMDApp& owner, const std::function<MmsResult()>& gate) : app(owner),access(gate) {}
    int ActiveBone() const noexcept { return source.owner ? marks.active : -1; }
    std::array<int32_t,4> Panels() const noexcept { return source.owner ? marks.panels : std::array<int32_t,4>{}; }
    MmsResult Read(Selection& view, const Members*& result) {
        if (auto r = Ready()) return r;
        Source now;
        auto& current = now.view;
        current.h = Header<Selection>();
        current.projectEpoch = view.projectEpoch;
        current.sceneRevision = app.SceneRevision();
        current.modelSlot = app.CameraMode() ? UINT32_MAX : app.SelectedModelSlot();
        now.generation = app.SceneGeneration();
        if (current.modelSlot != UINT32_MAX) {
            if (current.modelSlot >= kModelSlotCount || !app.ModelSlot(current.modelSlot)) return MMS_E_NOT_READY;
            const auto& model = *mdl::Mdl(app.ModelSlot(current.modelSlot));
            if (model.boneCount && !model.boneSelection) return MMS_E_NOT_READY;
            current.object = SceneObjectIdentity(&model);
            const auto* rows = timeline_rows::Current(&app);
            current.rowsRevision = rows ? rows->revision : 0;
            if (rows) now.layout = timeline_rows::detail::published.layout;
            else if (!source.view.rowsRevision && source.owner == &model && source.layout &&
                     source.layout->Matches(model)) now.layout = source.layout;
            else now.layout = Layout::Capture(model);
            if (!now.layout || (rows && !now.layout->Matches(model))) return MMS_E_STALE;
            now.owner = &model;
            now.boneMarks = model.boneSelection;
            now.faceMarks = model.displayFrames;
            now.morphTable = model.morphs;
        }
        const auto& old = source.view;
        const bool same = old.selectionRevision && current.projectEpoch == old.projectEpoch &&
            current.sceneRevision == old.sceneRevision && now.generation == source.generation &&
            current.modelSlot == old.modelSlot && Same(current.object,old.object) &&
            current.rowsRevision == old.rowsRevision && now.layout == source.layout &&
            now.owner == source.owner && now.boneMarks == source.boneMarks && now.faceMarks == source.faceMarks &&
            now.morphTable == source.morphTable && (!now.owner || marks.Matches(*now.owner));
        if (!same) {
            if (serial == UINT64_MAX) return MMS_E_NOT_READY;
            // Invalidate the old token before any allocation can fail.
            source.view.selectionRevision = 0;
            selected.clear();
            if (now.owner) {
                marks.Capture(*now.owner,now.layout->faces);
                marks.Export(*now.layout,selected);
            }
            if (selected.size() > UINT32_MAX) return MMS_E_MEMORY;
            current.memberCount = uint32_t(selected.size());
            current.selectionRevision = ++serial;
            source = std::move(now);
        }
        view = source.view;
        result = &selected;
        return MMS_OK;
    }
    MmsResult Prepare(const Selection& expected, uint32_t op, const Members& request,
                      std::unique_ptr<TimelineSelectionChange>& result) {
        if (auto r = Ready()) return r;
        if (!OrdinaryPluginSceneEditReady(app,false,nullptr)) return MMS_E_BUSY;
        if (!source.view.selectionRevision || std::memcmp(&source.view,&expected,sizeof(expected))) return MMS_E_STALE;
        if (!expected.rowsRevision || expected.modelSlot == UINT32_MAX) return MMS_E_NOT_READY;
        auto* live = source.Current(app);
        if (!live || !marks.Matches(*live)) return MMS_E_STALE;
        auto change = std::make_unique<Change>(*this);
        if (auto r = change->Build(op,request)) return r;
        result = std::move(change);
        return MMS_OK;
    }
    MmsResult PrepareGroups(const Selection& expected, const MmsModelGroupStateV1* items, uint32_t count,
                            std::unique_ptr<TimelineSelectionChange>& result) {
        if (!items || !count) return MMS_E_ARGUMENT;
        for (uint32_t i = 0; i < count; ++i)
            if (items[i].group < 2 || items[i].expanded > 1) return MMS_E_ARGUMENT;
        if (auto r = Ready()) return r;
        if (!OrdinaryPluginSceneEditReady(app, false, nullptr)) return MMS_E_BUSY;
        if (!source.view.selectionRevision || std::memcmp(&source.view, &expected, sizeof(expected)))
            return MMS_E_STALE;
        if (!expected.rowsRevision || expected.modelSlot == UINT32_MAX) return MMS_E_NOT_READY;
        auto* live = source.Current(app);
        if (!live || !marks.Matches(*live)) return MMS_E_STALE;
        auto change = std::make_unique<GroupChange>(*this, *live);
        if (auto r = change->Build(items, count)) return r;
        result = std::move(change);
        return MMS_OK;
    }
};
