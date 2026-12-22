// Same imported PMX and native panel as the key-selection regressions.
void CheckModelMembers(MMDApp* app, mdl::ModelRecord& model) {
    using Member = MmsModelMemberV1;
    using Members = std::vector<Member>;
    using View = MmsModelSelectionV1;
    using Change = std::unique_ptr<plugins::TimelineSelectionChange>;
    auto service = plugins::CreateTimelineSelectionProvider(*app, [] { return MMS_OK; });
    auto store = plugins::CreateSceneStore(app);
    plugins::SceneClient client;
    MmsTimelineApiV1 api{};
    SetExpanded(app, model, 3, false);
    MmsModelTracksV1 page{{sizeof(page), 1, 0}};
    MmsModelTrackV1 tracks[16]{};
    const bool ready = store->TimelineApi(client, api) == MMS_OK && api.readModelTracks &&
        api.readModelTrackLabels && api.readModelTracks(api.context, &page, tracks, 16, nullptr, 0) == MMS_OK &&
        page.rowsRevision && page.view.modelSlot == 0 && page.count == 11 && page.groupCount == 5 && page.boneCount == 1;
    Check(ready, "obtain the active model and all member identities from its full track list");
    if (!ready) return;

    // The original Facial header represents every morph, even those
    // authored under other headers. Preserve its two occurrences of Shared.
    Members facial;
    for (uint32_t i = page.groupCount; i < page.count; ++i)
        if (tracks[i].kind == MMS_TIMELINE_MORPH) facial.push_back({tracks[i].kind, tracks[i].index, i});
    const bool shape = facial.size() == 4 && facial[0].index == 0 && facial[1].index == 1 &&
        facial[2].index == 1 && facial[3].index == 2 && tracks[facial[1].track].group == 2 &&
        tracks[facial[2].track].group == 3 && (tracks[facial[2].track].flags & MMS_TIMELINE_COLLAPSED);
    Check(shape, "two distinct occurrences share an index across an open and a folded group");
    if (!shape) return;
    const Member bone{MMS_TIMELINE_BONE, 0, UINT32_MAX};
    const Member display{MMS_TIMELINE_DISPLAY, UINT32_MAX, UINT32_MAX};
    const Member shared{MMS_TIMELINE_MORPH, 1, UINT32_MAX};
    const auto read = [&](const Members& expected) {
        View view{{sizeof(view), 1, 0}};
        view.projectEpoch = 1;
        const Members* selected = nullptr;
        const auto rc = service->ReadMembers(view, selected);
        const auto equal = [](Member a, Member b) {
            return a.kind == b.kind && a.index == b.index && a.track == b.track;
        };
        Check(rc == MMS_OK && selected && view.selectionRevision && view.modelSlot == page.view.modelSlot &&
              view.memberCount == expected.size() && view.sceneRevision == app->SceneRevision() &&
              std::is_permutation(selected->begin(), selected->end(), expected.begin(), expected.end(), equal),
              "read back exactly the selected occurrences and one identity per selected bone");
        return view;
    };
    const auto apply = [&](const View& view, uint32_t op, const Members& request) {
        Change change;
        if (service->PrepareMembers(view, op, request, change) != MMS_OK || !change ||
            change->Publish() != MMS_OK) return false;
        change->Accept();
        change->Refresh();
        return true;
    };
    const auto lit = [&](int line) { return line >= 0 && line < 200 && app->PanelRowFlags()[line] != 0; };
    const auto visible = MorphRow(model, 2, 1), folded = Header(model, 3);
    const auto revision = app->SceneRevision();
    const auto dirty = app->SceneModified();
    const auto head = app->CurrentFrame();
    const auto active = model.selectedMorphs[0];
    const HWND combo = GetDlgItem(app->MainWindow(), panel::kMorphCombo0);
    const auto cursor = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    const auto keySelection = [&] {
        MmsTimelineSelectionV1 view{{sizeof(view), 1, 0}, 1};
        const std::vector<MmsSelectionKeyV1>* keys = nullptr;
        Check(service->Read(view, keys) == MMS_OK && keys && !keys->empty(), "read preselected key families");
        return view.selectionRevision;
    };
    const auto keys = keySelection();
    Click(app, 40, Header(model, 2));
    const auto initial = read({facial[0], facial[1], facial[2]});
    Check(initial.rowsRevision == page.rowsRevision && initial.object.generation == page.object.generation &&
          initial.object.id.lo == page.object.id.lo && initial.object.id.hi == page.object.id.hi &&
          Unselected(model, 2), "the native header omits the custom-only expression");
    Check(apply(initial, MMS_SELECTION_REPLACE, facial) && Selected(model, 0) && Selected(model, 1) &&
          Selected(model, 2) && lit(visible) && lit(folded) && lit(MorphRow(model, 4, 2)),
          "the complete Facial request includes custom and repeated references");
    const auto all = read(facial);
    Check(all.rowsRevision == initial.rowsRevision && all.selectionRevision != initial.selectionRevision,
          "a member change retires the selection token but keeps the row mapping");
    Check(apply(all, MMS_SELECTION_REPLACE, {facial[2]}) && !lit(visible) && lit(folded) &&
          !model.displayFrames[1].selected && model.displayFrames[2].selected,
          "one folded occurrence can be selected without its visible twin");
    MmsModelTrackLabelsV1 names{{sizeof(names), 1, 0}, page.object, page.rowsRevision, MMS_TIMELINE_TEXT_UTF8};
    MmsModelTrackLabelV1 labels[16]{};
    char text[2048]{};
    constexpr auto marked = MMS_TIMELINE_LABEL_MARKED | MMS_TIMELINE_LABEL_SELECTED;
    Check(api.readModelTrackLabels(api.context, &names, labels, 16, text, sizeof(text)) == MMS_OK &&
          !(labels[facial[1].track].flags & marked) && (labels[facial[2].track].flags & marked) == marked,
          "the independent label service reports the occurrence marks on the same layout");
    Check(apply(read({facial[2]}), MMS_SELECTION_ADD, {bone, shared, display}) &&
          model.selectedBone == 0 && lit(0) && lit(Child(model, 4, 0)) && lit(Child(model, 4, 0) + 1) &&
          Selected(model, 1) && model.displayKeyframesPresent,
          "one bone target covers repeated rows and the morph wildcard covers both occurrences");
    Check(apply(read({bone, facial[1], facial[2], display}), MMS_SELECTION_REMOVE, {bone, facial[1]}) &&
          model.selectedBone == -1 && !lit(0) && !lit(visible) && lit(folded) && model.displayKeyframesPresent,
          "REMOVE updates the active bone while preserving unrelated display and morph marks");

    const auto pair = read({facial[2], display});
    Change change;
    Check(service->PrepareMembers(pair, MMS_SELECTION_REPLACE, {{MMS_TIMELINE_BONE, 1, UINT32_MAX}, display},
                                  change) == MMS_E_NOT_FOUND && !change &&
          service->PrepareMembers(pair, MMS_SELECTION_ADD, {{MMS_TIMELINE_MORPH, 2, facial[1].track}},
                                  change) == MMS_E_NOT_FOUND && !change,
          "reject a missing bone or mismatched occurrence before any member changes");
    Check(apply(pair, MMS_SELECTION_CLEAR, {}) && !model.displayKeyframesPresent && !lit(folded),
          "failed plans leave the source current for a subsequent clear");
    const auto empty = read({});
    Check(service->PrepareMembers(empty, MMS_SELECTION_ADD, {bone, shared}, change) == MMS_OK && change,
          "stage a multi-target selection without changing it");
    SetExpanded(app, model, 3, true);
    Check(change && change->Publish() == MMS_E_STALE && !model.boneSelection[0] && Unselected(model, 1),
          "expansion between prepare and publication retires the entire request");
    change.reset();
    SetExpanded(app, model, 3, false);
    Check(service->PrepareMembers(read({}), MMS_SELECTION_ADD, {bone, display}, change) == MMS_OK && change,
          "stage against the republished rows");
    Click(app, 40, Header(model, 3));
    Check(change && change->Publish() == MMS_E_STALE && Selected(model, 1) && !model.displayKeyframesPresent &&
          !model.boneSelection[0], "an intervening native selection wins even without a new row revision");
    change.reset();

    model.displayFrames[2].selected = 0x41;
    const auto partial = read({facial[1], facial[2]});
    Check(service->PrepareMembers(partial, MMS_SELECTION_REPLACE, {bone, display}, change) == MMS_OK &&
          change && change->Publish() == MMS_OK && model.selectedBone == 0 && Unselected(model, 1) &&
          model.displayKeyframesPresent, "publish all row families before callback acceptance");
    change.reset();
    Check(model.selectedBone == -1 && !model.boneSelection[0] && !model.displayKeyframesPresent &&
          model.displayFrames[1].selected && model.displayFrames[2].selected == 0x41,
          "discard restores the exact source bytes and active bone");
    Check(keySelection() == keys && negative_frames::CellSelected(app, -4, visible) &&
          model.selectedMorphs[0] == active && SendMessageW(combo, CB_GETCURSEL, 0, 0) == cursor &&
          app->SceneRevision() == revision && app->SceneModified() == dirty && app->CurrentFrame() == head,
          "member operations preserve signed and positive key selection, active morph, scene and playhead");

    const auto before = read({facial[1], facial[2]});
    Check(service->PrepareMembers(before, MMS_SELECTION_CLEAR, {}, change) == MMS_OK && change,
          "prepare before model identity retirement");
    plugins::ForgetSceneObject(app->ModelSlot(0));
    const auto replacement = plugins::SceneObjectIdentity(app->ModelSlot(0));
    Check(replacement.generation != before.object.generation && change && change->Publish() == MMS_E_STALE &&
          model.displayFrames[2].selected == 0x41, "a reused model slot rejects the previous generation");
    change.reset();
    const auto after = read({facial[1], facial[2]});
    Check(after.object.generation == replacement.generation && apply(after, MMS_SELECTION_CLEAR, {}) &&
          Unselected(model, 1), "a fresh source can select after identity replacement");
}
