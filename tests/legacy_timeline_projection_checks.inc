// Included by legacy_root_memory_tests.cpp alongside the reference header.
#define CHECK_HIT_FIELD(reference, native, type) \
    static_assert(offsetof(Reference, reference) == offsetof(MMDAppState, native)); \
    static_assert(sizeof(Reference::reference) == sizeof(MMDAppState::native)); \
    static_assert(std::is_same_v<decltype(Reference::reference), type>);
CHECK_HIT_FIELD(hit_camera, rowHitBand0, int[200])
CHECK_HIT_FIELD(hit_light, rowHitBand1, int[200])
CHECK_HIT_FIELD(hit_shadow, rowHitBand2, int[200])
CHECK_HIT_FIELD(hit_physics, rowHitBand3, int[200])
CHECK_HIT_FIELD(hit_grid_object, rowHitAcc, int[200][200])
CHECK_HIT_FIELD(hit_grid_bone, rowHitBone, int[200][200])
CHECK_HIT_FIELD(hit_grid_morph, rowHitMorph, int[200][200])
CHECK_HIT_FIELD(hit_grid_config, rowHitIk, int[200][200])
#undef CHECK_HIT_FIELD

struct TimelineFixture {
    const MMDAppState& state;
    const plugins::LegacyMemoryCapacities& caps;
    MmsTimelineViewV1 view{};
    std::vector<MmsTimelineKeyV1> rows;
    unsigned reads = 0;
    static constexpr unsigned slots[]{251, 10, 11, 12, 13, 14, 15, 16, 17, 3, 254};
    bool badCursor = false;
    static MmsResult MMS_CALL Tracks(void* context, MmsAccessoryTracksV1* out, MmsAccessoryTrackV1* tracks,
                                    uint32_t capacity) {
        auto& source = *static_cast<TimelineFixture*>(context);
        if (!out || !tracks || capacity < std::size(slots)) return MMS_E_ARGUMENT;
        *out = {{sizeof(*out), 1, 0}, uint32_t(std::size(slots)), 254, source.view.listScroll};
        for (unsigned i = 0; i < out->count; ++i) {
            const auto slot = slots[i];
            tracks[i] = {{{slot, 1}, i+1}, slot, i, 0, 0};
            if (slot == 251) {
                tracks[i].cursor = source.badCursor ? 1 : 2;
                tracks[i].flags = MMS_TIMELINE_ACCESSORY_ACTIVE;
            }
            if (slot == 254) tracks[i].flags = MMS_TIMELINE_ACCESSORY_SELECTED;
        }
        return MMS_OK;
    }

    static MmsResult MMS_CALL Read(void* context, MmsTimelineViewV1* out, MmsTimelineKeyV1* keys, uint32_t capacity) {
        if (!out || !keys || !capacity || out->h.size != sizeof(*out) || out->h.major != 1 || out->h.minor)
            return MMS_E_ARGUMENT;
        auto& source = *static_cast<TimelineFixture*>(context);
        ++source.reads;
        *out = source.view;
        out->keyCount = static_cast<uint32_t>(source.rows.size());
        if (capacity < out->keyCount) return MMS_E_MEMORY;
        if (out->keyCount) std::memcpy(keys, source.rows.data(), out->keyCount * sizeof(*keys));
        return MMS_OK;
    }
    std::vector<MmsModelTrackV1> modelTracks;
    std::vector<MmsModelTimelineKeyV1> modelKeys;
    static MmsResult MMS_CALL ModelTracks(void* context, MmsModelTracksV1* out, MmsModelTrackV1* tracks,
                                          uint32_t capacity, MmsModelTimelineKeyV1* keys, uint32_t keyCapacity) {
        auto& source = *static_cast<TimelineFixture*>(context);
        ++source.reads;
        out->count = uint32_t(source.modelTracks.size());
        out->view.keyCount = uint32_t(source.modelKeys.size());
        if (out->count > capacity || out->view.keyCount > keyCapacity) return MMS_E_MEMORY;
        *out = {{sizeof(*out), 1, 0}, legacy_test::ModelMarks::Object(6), 8, source.view, out->count, 2, 1, 5};
        out->view.keyCount = uint32_t(source.modelKeys.size());
        std::copy(source.modelTracks.begin(), source.modelTracks.end(), tracks);
        std::copy(source.modelKeys.begin(), source.modelKeys.end(), keys);
        return MMS_OK;
    }
    unsigned invalidLabel = 0;
    static MmsResult MMS_CALL Labels(void* context, MmsModelTrackLabelsV1* out, MmsModelTrackLabelV1* labels,
                                     uint32_t capacity, char* text, uint32_t bytes) {
        auto& fixture = *static_cast<TimelineFixture*>(context);
        const auto expected = legacy_test::ModelMarks::Object(6);
        if (out->object.id.lo != expected.id.lo || out->object.id.hi != expected.id.hi || out->object.generation != expected.generation ||
            out->rowsRevision != 8 || out->format != MMS_TIMELINE_TEXT_STORED ||
            capacity < fixture.modelTracks.size() || bytes < fixture.modelTracks.size() * 3) return MMS_E_ARGUMENT;
        out->groupCount = 5;
        out->count = uint32_t(fixture.modelTracks.size());
        for (uint32_t i = 0; i < out->count; ++i) {
            const auto& track = fixture.modelTracks[i];
            const unsigned flags = i < 5 ? (track.flags & MMS_TIMELINE_COLLAPSED ? 0u : MMS_TIMELINE_LABEL_EXPANDED)
                : i == 5 ? MMS_TIMELINE_LABEL_MARKED | MMS_TIMELINE_LABEL_SELECTED : MMS_TIMELINE_LABEL_SELECTED;
            labels[i] = {track.kind, track.index, track.group, flags, out->byteCount, 2, i == 3 ? 0u : 1u};
            text[out->byteCount++] = char(0x95);
            text[out->byteCount++] = char(0x5c);
            if (i != 3) text[out->byteCount++] = char('A' + i % 26);
        }
        switch (fixture.invalidLabel) {
        case 1: ++out->object.generation; break;
        case 2: ++out->rowsRevision; break;
        case 3: ++labels[5].index; break;
        case 4: labels[5].offset = UINT32_MAX; break;
        case 5: labels[5].primaryBytes = UINT32_MAX; break;
        case 6: labels[3].flags ^= MMS_TIMELINE_LABEL_EXPANDED; break;
        case 7: return MMS_E_STALE;
        }
        return MMS_OK;
    }
    auto Capture() {
        const MmsTimelineApiV1 reader{{sizeof(reader), 1, 0}, this, Read, Tracks, ModelTracks, Labels};
        reads = 0;
        return std::make_unique<plugins::LegacySceneMemory>(state, legacy_test::ModelMarks{state,7}.Bind(caps), 1, 7, false, nullptr, false,
                                                            nullptr, plugins::LegacyMmdLayout{}, reader);
    }
    void Reject(MmsTimelineKeyV1 key, const char* message) {
        rows = {key};
        try { Capture(); } catch (const std::runtime_error&) { return; }
        throw std::runtime_error(message);
    }
    void CheckGlobalHits() {
        view = {{sizeof(view), 1, 0}, 0, 0, 40, UINT32_MAX, MMS_TIMELINE_MARQUEE | MMS_TIMELINE_DRAG_EXISTING};
        rows = {{MMS_TIMELINE_CAMERA, UINT32_MAX, 0, 0, 0, 0},
                {MMS_TIMELINE_CAMERA, UINT32_MAX, 3, 14, 0, MMS_TIMELINE_SELECTED},
                {MMS_TIMELINE_CAMERA, UINT32_MAX, 2, 30, 0, 0},
                {MMS_TIMELINE_LIGHT, UINT32_MAX, 0, 0, 0, MMS_TIMELINE_SELECTED},
                {MMS_TIMELINE_SHADOW, UINT32_MAX, 0, 0, 0, MMS_TIMELINE_SELECTED},
                {MMS_TIMELINE_GRAVITY, UINT32_MAX, 0, 0, 0, MMS_TIMELINE_SELECTED},
                {MMS_TIMELINE_ACCESSORY, 3, 0, 0, 9, 0},
                {MMS_TIMELINE_ACCESSORY, 3, 1, 31, 9, MMS_TIMELINE_SELECTED},
                {MMS_TIMELINE_ACCESSORY, 251, 2, 7, UINT32_MAX, MMS_TIMELINE_SELECTED}};
        const auto press = Capture();
        const auto& start = View(*press);
        for (const int* band : {start.hit_camera, start.hit_light, start.hit_shadow, start.hit_physics})
            Check(band[0] == 0 && band[1] == -1 && band[199] == -1, "global root or empty column");
        Check(reads == 1 && start.hit_camera[14] == 3 && start.hit_grid_object[0][9] == 0 &&
              start.hit_grid_object[9][0] == -1 && start.hit_grid_object[199][199] == -1, "global press grid");
        view.previewDelta = 2;
        const auto moved = Capture();
        const auto& drag = View(*moved);
        Check(drag.hit_camera[14] == -1 && drag.hit_camera[16] == 3 && drag.hit_camera[30] == 2 &&
              drag.hit_light[0] == 0 && drag.hit_grid_object[33][9] == 1 && start.hit_camera[14] == 3,
              "drag moved the wrong cells or changed the press snapshot");
        view.flags = MMS_TIMELINE_DRAG_NEW;
        const auto draft = Capture();
        Check(!View(*draft).marquee_active && !View(*draft).kf_selection[0].list &&
              View(*draft).hit_camera[16] == 3, "independent preview exposed a native drag list");
        view.flags = 0;
        view.previewDelta = 0;
        Reject({MMS_TIMELINE_CAMERA, UINT32_MAX, 1, 0, 0, 0}, "retired camera slot accepted");
        Reject({MMS_TIMELINE_CAMERA, UINT32_MAX, 5, 0, 0, 0}, "out-of-pool slot accepted");
        Reject({MMS_TIMELINE_CAMERA, UINT32_MAX, 3, 14, 0, 0}, "stale camera selection accepted");
        Reject({MMS_TIMELINE_ACCESSORY, 3, 0, 0, 200, 0}, "out-of-grid row accepted");
        Reject({MMS_TIMELINE_ACCESSORY, 255, 0, 0, 0, 0}, "invalid accessory owner accepted");
        Reject({MMS_TIMELINE_ACCESSORY, 3, 0, 0, 0, 0}, "a key for the wrong displayed accessory was accepted");
        badCursor = true;
        Reject({MMS_TIMELINE_ACCESSORY, 3, 0, 0, 9, 0}, "active cursor pointing into an empty slot was accepted");
        badCursor = false;
    }
    void CheckModelHits() {
        constexpr auto selected = MMS_TIMELINE_SELECTED;
        constexpr auto collapsed = MMS_TIMELINE_COLLAPSED;
        view = {{sizeof(view), 1, 0}, 0, 2, 40, 6, MMS_TIMELINE_MARQUEE | MMS_TIMELINE_DRAG_EXISTING, 0, 0};
        view.globalRowMask = (1u << MMS_TIMELINE_LIGHT) | (1u << MMS_TIMELINE_SHADOW);
        modelTracks = {{MMS_TIMELINE_BONE, 0, 0, 0, 0}, {MMS_TIMELINE_DISPLAY, UINT32_MAX, 1, 1, 0},
                       {MMS_TIMELINE_GROUP, 2, 2, 2, MMS_TIMELINE_TRACK_FACIAL},
                       {MMS_TIMELINE_GROUP, 3, 3, 3, 0}, {MMS_TIMELINE_GROUP, 4, 4, 6, 0},
                       {MMS_TIMELINE_MORPH, 0, 3, 4, 0}, {MMS_TIMELINE_MORPH, 0, 4, 7, 0},
                       {MMS_TIMELINE_BONE, 1, 3, 5, 0}, {MMS_TIMELINE_BONE, 1, 4, 8, 0}};
        modelKeys = {{MMS_TIMELINE_BONE, 0, 0, 0, selected}, {MMS_TIMELINE_BONE, 1, 1, 0, 0},
                     {MMS_TIMELINE_BONE, 1, 3, 4, selected}, {MMS_TIMELINE_MORPH, 0, 0, 0, 0},
                     {MMS_TIMELINE_MORPH, 0, 1, 5, selected}, {MMS_TIMELINE_DISPLAY, UINT32_MAX, 0, 0, 0},
                     {MMS_TIMELINE_DISPLAY, UINT32_MAX, 1, 6, selected},
                     {MMS_TIMELINE_BONE, 1, UINT32_MAX, -6, selected}};
        const auto expanded = Capture();
        const auto& r = View(*expanded);
        Check(!r.camera_row_enabled && r.light_row_enabled && r.selfshadow_row_enabled && !r.gravity_row_enabled,
              "model mode must retain global marks from the nested timeline view");
        const auto* model = r.model_data[6];
        const auto* headers = reinterpret_cast<const mdl::DisplayGroup*>(model->bone_list_row_names);
        const auto* bones = static_cast<const mdl::FrameGroup*>(model->display_frame_rows[0]);
        const auto* faces = static_cast<const mdl::FrameGroup*>(model->display_frame_rows[1]);
        Check(headers && bones && faces && model->keyframe_editor_toplevel_rows == 5 &&
              model->bone_display_rows == 2 && model->morph_display_rows == 2 &&
              headers[0].flags && headers[1].flags && !headers[3].nameEn[0] &&
              uint8_t(headers[3].name[0]) == 0x95 && headers[3].name[1] == 0x5c && !headers[3].name[2] &&
              faces[0].groupIndex == 1 && faces[1].groupIndex == 1 && faces[0].selected && !faces[1].selected &&
              bones[0].groupIndex == 3 && bones[1].groupIndex == 4 && bones[0].targetIndex == 1 &&
              !bones[0].selected && bones[1].nameEn[0] == 'I', "private bilingual headers and member records");
        plugins::LegacySceneMemoryView displayView;
        displayView.Refresh(expanded->CloneDetached());
        const auto privateModel = [&] { return static_cast<Reference*>(displayView.Root())->model_data[6]; };
        Check(privateModel()->bone_list_row_names != model->bone_list_row_names &&
              privateModel()->display_frame_rows[0] != bones && privateModel()->display_frame_rows[1] != faces,
              "three published tables must own independent storage");
        privateModel()->bone_list_row_names[0] = 'X';
        static_cast<mdl::FrameGroup*>(privateModel()->display_frame_rows[1])[0].selected = 0;
        Check(displayView.CaptureEdits().Blocks().size() == 2 && faces[0].selected && headers[0].name[0] != 'X',
              "label and member edits escaped the isolated copy");
        displayView.DiscardChanges();
        Check(privateModel()->bone_list_row_names[0] == headers[0].name[0] &&
              static_cast<mdl::FrameGroup*>(privateModel()->display_frame_rows[1])[0].selected,
              "discard failed to restore private display rows");
        Check(model->list_row_count == 9 && model->config_track_row == 1 &&
              model->row_tree_index[5] == 3 && model->row_tree_index[7] == 4 &&
              model->row_node[0] == 0 && model->row_node[2] == -999 && model->row_node[3] == -1 &&
              model->row_node[4] == -1 && model->row_node[6] == 1 && model->row_node[8] == 1 &&
              model->morph_row_map[0] == 4 && model->bone_row_map[1] == 8,
              "source grouping leaked into the reference layout");
        Check(r.hit_grid_bone[0][0] == -10 && r.hit_grid_bone[0][8] == 1 && r.hit_grid_morph[0][4] == -10 &&
              r.hit_grid_config[0][1] == -10 && !r.hit_grid_bone[4][8] && !r.hit_grid_morph[5][4] &&
              !r.hit_grid_config[6][1], "model roots or empty cells");
        Check(r.hit_grid_bone[6][8] == 3 && !r.hit_grid_bone[6][6] && r.hit_grid_morph[7][4] == 1 &&
              !r.hit_grid_morph[7][3] && !r.hit_grid_morph[7][7] && r.hit_grid_config[8][1] == 1 &&
              r.kf_selection[5].count == 2 && r.kf_selection[6].count == 1 && r.kf_selection[7].count == 1,
              "one preview and selection per logical key, no fabricated negative slot");
        const auto& source = *static_cast<const mdl::ModelRecord*>(state.modelSlots[6]);
        Check(model->bone_keyframe_pool[3].frame_no == 6 && model->morph_keyframe[1].frame_number == 7 &&
              model->configuration_keyframe[1].frame_number == 8 && source.boneKeys[3].frame == 4 &&
              source.morphKeys[1].frame == 5 && source.displayKeys[1].frame == 6, "model preview applied twice or leaked");
        displayView.Refresh(Capture());
        for (unsigned column = 0; column < 3; ++column) {
            auto& key = privateModel()->configuration_keyframe[1];
            if (column == 0) key.is_visible = 1;
            if (column == 1) key.ik_enabled_flags[0] = 0;
            if (column == 2) key.relation_setting[0] = {-2,0};
            const auto edits = displayView.CaptureEdits();
            Check(edits.ContainsPreviewKeys() &&
                  plugins::LegacyDisplayKeyProjection{}.Decode(displayView,edits) == MMS_E_BUSY,
                  "drag preview authorized a display key or one of its child columns");
            displayView.DiscardChanges();
        }
        std::cout << "PASS display preview blocks visibility, IK and parent writes\n";
        modelTracks[4].flags = modelTracks[6].flags = modelTracks[8].flags = collapsed;
        modelTracks[6].row = modelTracks[8].row = 6;
        const auto folded = Capture();
        const auto& group = View(*folded);
        Check(group.model_data[6]->bone_row_map[1] == -7 && group.hit_grid_bone[0][7] == -2 &&
              group.hit_grid_bone[6][7] == -1 && !group.hit_grid_bone[6][6] && group.hit_grid_morph[7][4] == 1 &&
              !group.hit_grid_morph[7][7], "folding a mixed native group must leave its classic morph in Facial");
        modelTracks[2].flags |= collapsed;
        const auto facial = Capture();
        Check(View(*facial).hit_grid_morph[0][2] == -2 && View(*facial).hit_grid_morph[7][2] == -1 &&
              View(*facial).hit_grid_bone[6][5] == -1, "fixed facial collapse projects all morph references");

        modelTracks[2].flags = MMS_TIMELINE_TRACK_FACIAL;
        modelTracks[4].flags = modelTracks[6].flags = modelTracks[8].flags = 0;
        view.listScroll = 3;
        const auto scrolled = Capture();
        const auto& a = View(*scrolled);
        Check(a.model_data[6]->list_scroll == 3 && !a.model_data[6]->config_track_row &&
              a.hit_grid_morph[7][1] == 1 && a.hit_grid_bone[6][5] == 3 && !a.hit_grid_config[8][0] &&
              a.kf_selection[7].count == 1, "hidden display key retained in the private drag");
        view.listScroll = 8;
        const auto retired = Capture();
        const auto& b = View(*retired);
        Check(a.model_data[6]->list_scroll == 3 && b.model_data[6]->list_scroll == 8 &&
              b.hit_grid_bone[0][0] == -10 && !b.hit_grid_bone[6][0] && !b.hit_grid_morph[7][0] &&
              !b.model_data[6]->morph_row_map[0] && !b.model_data[6]->bone_row_map[1] &&
              b.kf_selection[5].count == 2, "scrolled tracks must not replace the pinned root");
        modelTracks[0].index = 1;
        const auto root = Capture();
        const auto& pinned = View(*root);
        Check(pinned.model_data[6]->list_selected_bone == 1 && pinned.model_data[6]->row_node[0] == 1 &&
              pinned.hit_grid_bone[0][0] == 1 && pinned.hit_grid_bone[6][0] == 3 &&
              !source.displayRootBone && !b.model_data[6]->list_selected_bone,
              "a nonzero pinned bone must come from the service and stay private");
        modelTracks[0].index = 0;
        const auto detached = scrolled->CloneDetached();
        const auto* copy = View(*detached).model_data[6];
        Check(copy->morph_row_map != a.model_data[6]->morph_row_map && copy->morph_row_map[0] == 1 &&
              copy->bone_row_map != a.model_data[6]->bone_row_map && copy->bone_row_map[1] == 5,
              "worker snapshot shares no row arrays");
        view.listScroll = 0;
        const auto reject = [&] {
            try { Capture(); } catch (const std::runtime_error&) { return true; }
            return false;
        };
        view.globalRowMask = 0x10;
        Check(reject(), "model mode accepted an invalid global row mask");
        view.globalRowMask = 1u << MMS_TIMELINE_GRAVITY;
        for (invalidLabel = 1; invalidLabel <= 7; ++invalidLabel)
            Check(reject(), "an inconsistent label sample was published");
        invalidLabel = 0;
        modelKeys.push_back(modelKeys[2]);
        Check(reject(), "duplicate logical key accepted");
        modelKeys.pop_back();
        modelTracks[8].group = 5;
        Check(reject(), "missing group accepted");
        modelTracks[8].group = 4;
        modelTracks[8].index = 2;
        Check(reject(), "member outside the model accepted");
        modelTracks[8].index = 1;
        // Force a retry. Only the last of the many references should have a hit.
        for (unsigned n = 0; n != 128; ++n)
            modelTracks.insert(modelTracks.begin() + 5, {MMS_TIMELINE_MORPH, 0, 3, 4+n, 0});
        const auto large = Capture();
        const auto stableBones = privateModel()->display_frame_rows[0];
        displayView.Refresh(large->CloneDetached());
        const auto* refreshed = static_cast<const Reference*>(displayView.Root());
        Check(!refreshed->camera_row_enabled && !refreshed->light_row_enabled && !refreshed->selfshadow_row_enabled &&
              refreshed->gravity_row_enabled && r.light_row_enabled && !r.gravity_row_enabled,
              "model track retry must publish the fresh row mask without changing earlier snapshots");
        Check(privateModel()->morph_display_rows == 130 && privateModel()->display_frame_rows[0] == stableBones &&
              static_cast<mdl::FrameGroup*>(privateModel()->display_frame_rows[1])[129].groupIndex == 1,
              "same-generation member growth moved the other table");
        displayView.Refresh(expanded->CloneDetached());
        Check(privateModel()->morph_display_rows == 2 && privateModel()->display_frame_rows[0] == stableBones &&
              displayView.CaptureEdits().Blocks().empty(), "same-generation member shrink or stale payload");
        Check(reads == 2 && View(*large).hit_grid_morph[7][132] == 1 && !View(*large).hit_grid_morph[7][4] &&
              View(*large).kf_selection[6].count == 1, "model list retry or repeated morph selection");
        modelTracks.insert(modelTracks.begin() + 5, 72, {MMS_TIMELINE_MORPH, 0, 3, UINT32_MAX, 0});
        const auto bottom = Capture();
        Check(View(*bottom).model_data[6]->list_row_count == 209 &&
              View(*bottom).model_data[6]->morph_row_map[0] == 199 &&
              View(*bottom).hit_grid_morph[7][199] == 1 && !View(*bottom).hit_grid_morph[7][198] &&
              !View(*bottom).model_data[6]->bone_row_map[1], "the 200-row projection must clip before linking");
    }
};
