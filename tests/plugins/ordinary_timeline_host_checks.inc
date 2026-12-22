namespace ordinary_timeline_checks {
void Command(MMDApp& app, unsigned id) {
    SendMessageW(app.MainWindow(), WM_COMMAND, id, 0);
    FlushObjectUi(&app);
}

void ChooseTimeline(MMDApp& app, bool global) {
    const auto window = app.MainWindow();
    const auto combo = GetDlgItem(window, panel::kMainComboModel);
    auto* model = mdl::Mdl(app.ModelSlot(0));
    const int index = global ? 0 : model->comboSelIndex;
    Check(combo && SendMessageW(combo, CB_SETCURSEL, index, 0) == index, "select real timeline combo entry");
    SendMessageW(window, WM_COMMAND, MAKEWPARAM(panel::kMainComboModel, CBN_SELCHANGE),
        reinterpret_cast<LPARAM>(combo));
    FlushObjectUi(&app);
    Check((app.CameraMode() != 0) == global && (global || app.SelectedModel() == app.ModelSlot(0)),
        "timeline combo activates camera/light or the loaded model");
}

template<class Key>
Key* FindKey(Key* keys, unsigned root, unsigned frame) {
    for (auto index = keys[root].next; index; index = keys[index].next)
        if (keys[index].frame == frame) return keys + index;
    return nullptr;
}

bool HasSignedCamera(const MMDApp& app, int frame) {
    std::pair<int, bool> result{frame, false};
    negative_frames::VisitRegisteredCameraKeys(app, &result, [](void* data, const negative_frames::RegisteredCameraKey& key) {
        auto& query = *static_cast<std::pair<int, bool>*>(data);
        if (key.frame == query.first) query.second = true;
    });
    return result.second;
}

bool HasSignedBone(const MMDApp& app, const unsigned char* model, int bone, int frame) {
    struct Query { int bone, frame; bool found; } result{bone, frame, false};
    negative_frames::VisitRegisteredBoneKeys(app, model, &result, [](void* data, const negative_frames::RegisteredBoneKey& key) {
        auto& query = *static_cast<Query*>(data);
        if (key.bone == query.bone && key.frame == query.frame) query.found = true;
    });
    return result.found;
}

void Reopen(MMDApp& app, plugins::SharedHistory& history, const wchar_t* filename,
            const std::function<void()>& afterSave = {}) {
    const auto project = std::filesystem::absolute(filename);
    Check(SaveSceneCopy(&app, project.c_str()), "save ordinary timeline edits through PMM writer");
    if (afterSave) afterSave();
    Check(LoadSceneFile(project.c_str()), "reopen ordinary timeline PMM through production loader");
    FlushObjectUi(&app);
    Check(plugins::NativeHistory(&app) == &history && !plugins::BoundNativePoseHistory(&app) &&
        !history.UndoCount() && !history.RedoCount(), "PMM reopen keeps ordinary runtime and clears previous-scene history");
}

void SeekTimeline(MMDApp& app, int frame) {
    const auto window = app.MainWindow();
    const auto field = GetDlgItem(window, panel::kCurrentFrameEdit);
    SetFocus(window);
    Check(field && SetWindowTextW(field, std::to_wstring(frame).c_str()), "set the real current-frame edit control");
    SendMessageW(field, WM_KEYDOWN, VK_RETURN, 0);
    FlushObjectUi(&app);
    Check(app.CurrentFrame() == frame, "current-frame edit commits the signed playback head");
}

using GlobalValues = std::array<float, 2>;
void RegisterGlobalValues(MMDApp& app, int frame, const GlobalValues& values) {
    SeekTimeline(app, frame);
    app.CameraPositionX() = values[0];
    Command(app, 452);
    app.LightColor()[0] = values[1];
    Command(app, 468);
}

GlobalValues ReadGlobalPose(MMDApp& app) { return {app.CameraPositionX(), app.LightColor()[0]}; }
GlobalValues ReadGlobalRoots(MMDApp& app) { return {app.CameraKeys()[0].eye[0], app.LightKeys()[0].color[0]}; }

MmsUiCurveParametersV1 SignedHandle(MMDApp& app, unsigned axis, int first, int last) {
    const MmsUiCurveOptionsV1 options{MMS_UI_CURVE_VALUE, (std::min)(3u, axis), axis, 0};
    Check(curve_host::ApplyEditorOptions(app, options) == MMS_OK, "switch to the signed scalar editor");
    MmsUiCurveParametersV1 p{};
    const auto rc = interpolation_ui::ReadCurveParameters(app, p, plugins::CurveRead::Selection);
    if (rc || p.xMin != first || p.xMax != last || p.axis != axis || p.selectedCount != 1)
        std::printf("signed Value rc=%d axis=%u marks=%u range=%g..%g\n", rc, p.axis, p.selectedCount, p.xMin, p.xMax);
    Check(!rc && p.axis == axis && p.selectedCount == 1 && p.xMin == first && p.xMax == last,
          "read the full-precision incoming signed interval in the real editor");
    return p;
}

void SignedBoneRateRoundTrip(MMDApp& app, plugins::SharedHistory& history, unsigned bone) {
    namespace nf = negative_frames;
    ChooseTimeline(app, false);
    MmsBoneMotionKeyV1 seed[2]{};
    for (unsigned i = 0; i < 2; ++i) {
        auto& row = seed[i];
        row.h = {sizeof(row), 1, 0};
        row.frame = i ? -16 : -24;
        row.flags = MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_MOTION_KEY_PHYSICS_KNOWN |
                    (i ? MMS_MOTION_KEY_PHYSICS_DISABLED : 0u);
        row.position[0] = i ? 5 : 1;
        row.rotation[3] = 1;
        row.scale[0] = row.scale[4] = row.scale[8] = 1;
        const auto linear = bone_scale::LinearCurve();
        for (unsigned p = 0; p < 4; ++p) {
            row.scaleInterpolation[p] = linear[p];
            std::fill_n(row.interpolation + 4 * p, 4, linear[p]);
        }
        row.interpolation[0] = 32;
        row.interpolation[8] = 95;
        row.interpolation[12] = 36;
    }
    std::shared_ptr<plugins::HistoryChange> change;
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> tx;
    Check(plugins::PlanSignedBoneMotionRange(app, history, 0, -24, -16, {{bone, seed, 2}}, change) == MMS_OK &&
          change && history.PrepareNative(plugins::kBoneMotionRangeHistoryLabel, std::move(change), tx) == MMS_OK &&
          history.CommitNative(std::move(tx)) == MMS_OK, "prepare native signed bone intervals before PMM save");
    auto* raw = app.ModelSlot(0);
    for (unsigned group = 0; group < mdl::Mdl(raw)->groupCount; ++group) mdl::DisplayGroups(raw)[group].flags = 1;
    PostLanguageSweep(&app);
    Check(nf::SelectCell(&app, -16, int(mdl::Mdl(raw)->boneKeyIndices[bone]), false),
          "select the native negative bone interval");
    auto* pool = mdl::Mdl(app.ModelSlot(0))->boneKeys;
    auto* positive = FindKey(pool, bone, 16);
    Check(positive != nullptr, "the existing positive bone interval remains available");
    positive->allocated = 1;
    SelectionReeval(&app);
    std::wstring error;
    Check(plugins::CommitRateHandle(app, false, 0, 0, 1, true, 32, 84, error) &&
          plugins::CommitRateHandle(app, false, 0, bone_scale::kInterpScaleChannel, 2, false, 96, 88, error) &&
          history.UndoCount() == 3, "commit signed X with its mirror and mixed scale timing");
    FlushObjectUi(&app);
    seed[0].interpolation[12] = 43;
    seed[1].interpolation[4] = 84;
    seed[1].scaleInterpolation[2] = 96;
    seed[1].scaleInterpolation[3] = 88;
    const auto verify = [&] {
        auto* model = app.ModelSlot(0);
        auto* live = mdl::Mdl(model)->boneKeys;
        const auto* key = FindKey(live, bone, 16);
        Check(key && key->interpolation[0] == 32 && key->interpolation[4] == 84 &&
              bone_scale::KeyCurve(model, int(key - live)) == bone_scale::Curve{20,20,96,88},
              "positive X and scale controls survive the mixed edit");
        std::vector<nf::RegisteredBoneKey> rows;
        nf::VisitRegisteredBoneKeys(app, model, &rows, [](void* out, const nf::RegisteredBoneKey& row) {
            static_cast<std::vector<nf::RegisteredBoneKey>*>(out)->push_back(row);
        });
        for (const auto& expected : seed) {
            const auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
                return row.bone == int(bone) && row.frame == expected.frame;
            });
            Check(it != rows.end() && it->nativeControls && it->physicsKnown &&
                  it->physicsDisabled == (expected.frame == -16) && it->selected == (expected.frame == -16) &&
                  std::equal(it->interpolation.begin(), it->interpolation.end(), expected.interpolation) &&
                  std::equal(it->scaleInterpolation.begin(), it->scaleInterpolation.end(), expected.scaleInterpolation),
                  "signed PMM row keeps all control bytes, selection and physics flags");
        }
        BoneMotionSample sample{};
        const auto motion = nf::ModelSamplingState::Capture(app, model, 64ull * 1024 * 1024);
        const double midpoint = 1. + 4. * (3 * (84 + 36) + 127) / (8 * 127);
        Check(motion && motion->SampleBone(int(bone), -20, sample) &&
              std::abs(sample.position[0] - midpoint) < .002 && HasSignedBone(app, model, int(bone), -6),
              "sample the edited negative Bezier and preserve the old linear neighbor");
    };
    verify();
    Reopen(app, history, L"ordinary-signed-bone-rate.pmm");
    verify();
    std::puts("PASS signed bone Rate PMM reload, mixed scale, mirror, physics and midpoint");
    const auto selectValue = [&] {
        ChooseTimeline(app, false);
        auto* model = mdl::Mdl(app.ModelSlot(0));
        model->selectedBone = bone;
        FindKey(model->boneKeys, bone, 16)->allocated = 0;
        SelectionReeval(&app);
        return SignedHandle(app, 0, -24, -16);
    };
    const auto base = selectValue();
    const MmsUiGeometryPointV1 request{-21.8125, 6.125};
    MmsUiGeometryPointV1 effective{};
    Check(interpolation_ui::PreviewCurveParameter(base, 1, request, effective) == MMS_OK &&
          interpolation_ui::CommitCurveParameter(app, base, 1, request, effective) == MMS_OK &&
          history.UndoCount() == 1, "commit a signed absolute bone control above both endpoints");
    FlushObjectUi(&app);
    const auto store = plugins::CreateEvaluationStore(&app);
    plugins::EvaluationStore::Client client;
    client.owner = store.get();
    const auto api = store->Api(client);
    const auto readValue = [&](int previousFrame, uint32_t extraAxes = 0) {
        const MmsEvaluationSourceQueryV1 query{plugins::Header<MmsEvaluationSourceQueryV1>()};
        MmsHandle source = 0;
        MmsBoneMotionTrackV1 track{};
        Check(api.createBoneMotionSource(api.context, &query, &source) == MMS_OK &&
              api.boneMotionTrackAt(api.context, source, bone, &track) == MMS_OK,
              "capture the registered bone track through the evaluation API");
        std::vector<MmsBoneMotionKeyV1> keys(track.keyCount);
        Check(api.readBoneMotionKeys(api.context, source, track.firstKey, track.keyCount, keys.data()) == MMS_OK,
              "enumerate bone motion keys without the curve editor selection");
        const auto destination = std::find_if(keys.begin(), keys.end(), [](const auto& key) { return key.frame == -16; });
        Check(destination != keys.end() && destination != keys.begin() && destination[-1].frame == previousFrame,
              "resolve the current incoming interval from the frozen registration order");
        const auto index = track.firstKey + uint32_t(destination - keys.begin());
        constexpr MmsString id{MMS_EVALUATION_DATA_SIGNED_BONE_VALUES, sizeof(MMS_EVALUATION_DATA_SIGNED_BONE_VALUES) - 1};
        MmsSignedBoneValuesV1 values{};
        values.h = plugins::Header<MmsSignedBoneValuesV1>();
        Check(api.queryData && api.queryData(api.context, source, index, id, nullptr, 0) == MMS_OK &&
              api.queryData(api.context, source, index, id, &values, sizeof(values)) == MMS_OK &&
              plugins::Same(values.bone, track.bone) && values.keyIndex == index && values.frame == -16 &&
              values.storedAxes == (MMS_SIGNED_BONE_VALUE_X | extraAxes) &&
              values.activeAxes == ((previousFrame == -24 ? MMS_SIGNED_BONE_VALUE_X : 0u) | extraAxes),
              "query signed X by flat key index and distinguish stored handles from active overrides");
        Check(api.release(api.context, source) == MMS_OK && !store->HasLeases(client), "release the bone motion lease");
        return values;
    };
    const auto verifyValue = [&] {
        const auto live = selectValue();
        const auto values = readValue(-24);
        const auto& x = values.axes[0];
        const double span = x.lastFrame - x.firstFrame;
        const MmsSignedBoneValueAxisV1 empty{};
        Check(x.firstFrame == -24 && x.lastFrame == -16 && x.startValue == live.startValue && x.endValue == live.endValue &&
              x.outWeight == live.weights[0] && x.inWeight == live.weights[1] &&
              x.firstFrame + x.outWeight * span == live.controls[0].x &&
              x.lastFrame - x.inWeight * span == live.controls[1].x &&
              std::abs(x.startValue + x.outSlope * x.outWeight * span - live.controls[0].y) < 1e-12 &&
              std::abs(x.endValue - x.inSlope * x.inWeight * span - live.controls[1].y) < 1e-12 &&
              !std::memcmp(&values.axes[1], &empty, sizeof(empty)) && !std::memcmp(&values.axes[2], &empty, sizeof(empty)),
              "both public X handles match the editor and absent Y and Z have no stored controls");
        const auto motion = nf::ModelSamplingState::Capture(app, app.ModelSlot(0), 64ull * 1024 * 1024);
        BoneMotionSample sample{};
        const double at = (-40 + 3 * (effective.x + base.controls[1].x)) / 8;
        const double expected = (6 + 3 * (effective.y + base.controls[1].y)) / 8;
        Check(live.controls[0].x == effective.x && live.controls[0].y == effective.y &&
              live.controls[1].y == base.controls[1].y && live.weights[1] == base.weights[1] &&
              motion && motion->SampleBone(int(bone), at, sample) && std::abs(sample.position[0] - expected) < .0001,
              "PMM keeps both bone handles, the facing weight and fractional overshoot sample");
        return values;
    };
    const auto saved = verifyValue();
    Reopen(app, history, L"ordinary-signed-bone-value.pmm", [&] {
        Check(nf::RegisterBone(app.ModelSlot(0), int(bone), -20), "insert a temporary predecessor after the PMM save");
        const auto dormant = readValue(-20);
        Check(plugins::Same(dormant.bone, saved.bone) && !std::memcmp(dormant.axes, saved.axes, sizeof(saved.axes)),
              "insertion deactivates X without rebinding or discarding the original segment");
        Check(nf::SelectCell(&app, -16, int(mdl::Mdl(app.ModelSlot(0))->boneKeyIndices[bone]), false),
              "reselect the stored destination after insertion");
        SelectionReeval(&app);
        const auto y = SignedHandle(app, 1, -20, -16);
        const MmsUiGeometryPointV1 outgoing{-19., 2.125};
        MmsUiGeometryPointV1 accepted{};
        Check(interpolation_ui::PreviewCurveParameter(y, 1, outgoing, accepted) == MMS_OK &&
              interpolation_ui::CommitCurveParameter(app, y, 1, outgoing, accepted) == MMS_OK,
              "author another axis without reactivating the old X interval");
        const auto mixed = readValue(-20, MMS_SIGNED_BONE_VALUE_Y);
        const auto& axis = mixed.axes[1];
        Check(!std::memcmp(&mixed.axes[0], &saved.axes[0], sizeof(saved.axes[0])) &&
              axis.firstFrame == -20 && axis.lastFrame == -16 &&
              std::abs(axis.startValue + axis.outSlope * axis.outWeight * 4 - accepted.y) < 1e-12,
              "the same destination exposes a dormant X and active Y with independent predecessors");
    });
    const auto restored = verifyValue();
    Check(plugins::Same(restored.bone, saved.bone) && !std::memcmp(restored.axes, saved.axes, sizeof(saved.axes)),
          "signed bone Value ABI preserves exact axes across dormancy and PMM reload");
    std::puts("PASS signed bone Value PMM reload, precision, overshoot and fractional sampling");
}

void CheckTargetHandleSource(MMDApp& app, unsigned bone) {
    using namespace plugins;
    const auto store = CreateEvaluationStore(&app);
    EvaluationStore::Client client, foreign;
    client.owner = foreign.owner = store.get();
    const auto api = store->Api(client);
    MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
    MmsBoneMotionInfoV1 model{};
    MmsHandle rows{}, source{}, morphs{};
    Check(api.createBoneMotionSource(api.context, &query, &rows) == MMS_OK &&
          api.describeBoneMotion(api.context, rows, &model) == MMS_OK,
          "read the active model reference through the registered snapshot");
    query.object = model.object;
    constexpr auto channels = MMS_EVALUATION_CAP_BONE_CHANNELS | MMS_EVALUATION_CAP_MORPH_WEIGHTS;
    MmsEvaluationBoneV1 channel{};
    Check(store->SupportsBoneCurveEdit() &&
          api.createSourceChannels(api.context, &query, channels, &source) == MMS_OK &&
          api.createSourceChannels(api.context, &query, MMS_EVALUATION_CAP_MORPH_WEIGHTS, &morphs) == MMS_OK &&
          api.boneAt(api.context, source, bone, &channel) == MMS_OK,
          "resolve a bone and its editable curves from a combined source");
    const MmsBoneCurveHandleV1 input{Header<MmsBoneCurveHandleV1>(), model.object, channel.id,
        2, MMS_BONE_CURVE_INCOMING, 0, 8, 7, 3.25};
    MmsBoneCurvePreviewV1 result{Header<MmsBoneCurvePreviewV1>()};
    Check(!store->PreviewBoneCurve(client, source, &input, &result) && !result.changed &&
          result.first.outSlope == .5 && result.last.inSlope == -.25,
          "submitting the exact visible handle preserves both slopes");
    const auto saved = result;
    const auto reject = [&](MmsBoneCurveHandleV1 r, MmsResult expected) {
        Check(store->PreviewBoneCurve(client, source, &r, &result) == expected &&
              !std::memcmp(&saved, &result, sizeof(result)), "a rejected preview preserves every output byte");
    };
    auto r = input; ++r.h.minor; reject(r, MMS_E_VERSION);
    r = input; --r.h.size; reject(r, MMS_E_ARGUMENT);
    r = input; ++r.model.generation; reject(r, MMS_E_STALE);
    r = input; r.bone.hi ^= 1ull << 63; reject(r, MMS_E_NOT_FOUND);
    r = input; r.firstFrame = 1; reject(r, MMS_E_STALE);
    r = input; r.lastFrame = 10; reject(r, MMS_E_NOT_FOUND);
    r = input; r.axis = 1; r.lastFrame = 6; r.frame = 5; reject(r, MMS_E_UNSUPPORTED);
    r = input; r.axis = 6; r.lastFrame = 12; r.value = -1; reject(r, MMS_E_ARGUMENT);
    r = input; r.value = (std::numeric_limits<double>::quiet_NaN)(); reject(r, MMS_E_ARGUMENT);
    MmsResult threadStatus = MMS_OK;
    std::thread worker([&] { threadStatus = store->PreviewBoneCurve(client, source, &input, &result); });
    worker.join();
    Check(threadStatus == MMS_E_THREAD &&
          store->PreviewBoneCurve(foreign, source, &input, &result) == MMS_E_NOT_FOUND &&
          store->PreviewBoneCurve(client, rows, &input, &result) == MMS_E_UNSUPPORTED &&
          store->PreviewBoneCurve(client, morphs, &input, &result) == MMS_E_UNSUPPORTED &&
          !std::memcmp(&saved, &result, sizeof(result)), "preview rejects foreign, non-bone and registration leases");
    LARGE_INTEGER start{}, end{}, frequency{};
    QueryPerformanceFrequency(&frequency);
    constexpr int iterations = 10000;
    r = input;
    bool correct = true;
    QueryPerformanceCounter(&start);
    for (int i = 0; i < iterations; ++i) {
        r.value = 2.0 + (i % 64) / 64.0;
        correct &= store->PreviewBoneCurve(client, source, &r, &result) == MMS_OK &&
                   result.changed == 1 && result.frame == 7 && result.value == r.value &&
                   result.first.outWeight == .625 && result.first.outSlope == .5;
    }
    QueryPerformanceCounter(&end);
    Check(correct, "continuous preview retains the opposite handle");
    std::printf("PASS %d combined-source bone previews %.3f us/call including assertions\n",
                iterations, 1.e6 * (end.QuadPart - start.QuadPart) / (frequency.QuadPart * iterations));
    store->Retire(client);
    result = saved;
    reject(input, MMS_E_NOT_READY);
    Check(!api.release(api.context, rows) && !api.release(api.context, source) &&
          !api.release(api.context, morphs) && !store->HasLeases(client), "release all retired sources");
}

void PositiveBoneCurveRoundTrip(MMDApp& app, plugins::SharedHistory& history, unsigned bone) {
    namespace ac = animation_curve;
    ChooseTimeline(app, false);
    // Each axis owns one different interior key. Only their union is visible
    // in the registered rows, so no row can stand in for all nine tracks.
    constexpr int middle[] = {9, 6, 8, 11, 22, 15, 12, 13, 14};
    constexpr double values[][3] = {
        {0, 9, 24}, {-2, 4, 6}, {1, 3, 2},
        {0, 0, 45}, {170, -510, 735.125}, {0, 0, -30},
        {1, 2.5, 4}, {1, 1.8125, 2.5}, {1, 1.4375, 1.75}
    };
    bone_curve::Tracks tracks;
    for (unsigned lane = 0; lane < tracks.size(); ++lane) {
        const auto interpolation = lane == 1 ? ac::Interpolation::Step :
            lane == 2 ? ac::Interpolation::Bezier : ac::Interpolation::Linear;
        const int frames[] = {0, middle[lane], 24};
        for (unsigned k = 0; k < 3; ++k)
            tracks[lane].keys.push_back({frames[k], values[lane][k], -.25, .5, .125, .625,
                                         interpolation, ac::Tangent::Free});
    }
    const auto expected = bone_curve_sync_host_checks::Encode(tracks);
    std::string error;
    Check(bone_curve::Write(app.ModelSlot(0), int(bone), tracks, error),
          "seed distinct positive translation, Euler rotation and scale keys");
    const auto verifyTracks = [&](bool quaternion) {
        bone_curve::Tracks saved;
        bool mode = !quaternion;
        Check(bone_curve::ReadDetached(app.ModelSlot(0), int(bone), saved, &mode) &&
              mode == quaternion && bone_curve_sync_host_checks::Encode(saved) == expected,
              "all nine sparse axes keep their exact controls, winding, tangents and rotation mode");
    };
    const auto verifyPose = [&](const BoneMotionSnapshot& source, bool quaternion) {
        BoneMotionSample sample{};
        Check(source.SampleChannels(int(bone), 5.5, sample) == BoneMotionStatus::Ok,
              "sample fractional frame from the detached positive bone channels");
        const auto close = [](double a, double b) { return std::abs(a - b) < 1e-5; };
        // Z's cubic at u=1/2 has times (0,5,7,8) and values (1,3.5,3.25,3).
        Check(close(sample.position[0], 5.5) && close(sample.position[1], -2) &&
              close(sample.position[2], 3.03125) && close(sample.scale.v[0], 1.6875) &&
              close(sample.scale.v[4], 1.34375) && close(sample.scale.v[8], 1.171875),
              "read linear, step, weighted cubic and independently timed scale at frame 5.5");
        // RX's frame 11 splits the RY interval even though only RY turns.
        // Euler goes through zero. The short arc from 170 to -170 goes through 180.
        const auto& q = sample.rotation;
        Check(close(q[0], 0) && close(q[2], 0) && close(std::abs(q[1]), quaternion ? 1 : 0) &&
              close(std::abs(q[3]), quaternion ? 0 : 1), "sample rotation using the union of rotation frames");
    };
    for (bool quaternion : {false, true}) {
        Check(bone_curve::SetQuaternionInterpolation(app.ModelSlot(0), int(bone), quaternion),
              "switch rotation sampling without rewriting the registration mirror");
        verifyTracks(quaternion);
        const auto before = BoneMotionSnapshot::Capture(app.ModelSlot(0));
        verifyPose(*before, quaternion);
        Reopen(app, history, quaternion ? L"ordinary-bone-quaternion.pmm" : L"ordinary-bone-euler.pmm");
        verifyTracks(quaternion);
        verifyPose(*before, quaternion);
        verifyPose(*BoneMotionSnapshot::Capture(app.ModelSlot(0)), quaternion);
        CheckTargetHandleSource(app, bone);
        verifyTracks(quaternion);
    }
    std::puts("PASS positive bone PMM reload, exact sparse axes, Euler winding and quaternion union sampling");
}

void Drag(MMDApp& app, plugins::SharedHistory& history, bool global) {
    namespace nf = negative_frames;
    ChooseTimeline(app, global);
    const auto window = app.MainWindow();
    RECT client{};
    Check(GetClientRect(window, &client) && client.right > 640, "host can display the signed timeline fixture");
    app.SidebarWidth() = 640;
    app.SidebarRatio() = static_cast<float>(640.0 / client.right);
    HandleWindowSize(&app);

    constexpr int bone = 1;
    int row = 0;
    if (!global) {
        auto* raw = app.SelectedModel();
        auto& model = *mdl::Mdl(raw);
        Check(model.boneCount > bone, "model drag fixture contains a movable non-root bone");
        model.boneListPos = 0;
        for (unsigned group = 0; group < model.groupCount; ++group)
            mdl::DisplayGroups(raw)[group].flags = 1;
        std::fill_n(model.boneSelection, model.boneCount, 0);
        model.boneSelection[bone] = 1;
        model.selectedBone = bone;
        PostLanguageSweep(&app);
        row = static_cast<int>(model.boneKeyIndices[bone]);
        Check(row > 0 && row < 10, "movable bone has a painted timeline row");
    }
    const auto setX = [&](float x) {
        if (global) app.CameraPositionX() = x;
        else {
            auto& model = *mdl::Mdl(app.SelectedModel());
            model.boneTable[bone].trans[0] = x;
            model.bonePhysicsState[bone] = 1;
        }
    };
    const auto registerSigned = [&](int frame) {
        return global ? nf::RegisterGlobal(&app, nf::Global::Camera, frame) :
            nf::RegisterBone(app.SelectedModel(), bone, frame);
    };
    const auto hasSigned = [&](int frame) {
        return global ? HasSignedCamera(app, frame) : HasSignedBone(app, app.ModelSlot(0), bone, frame);
    };
    const auto hasPositive = [&](unsigned frame) {
        if (global) {
            const auto* key = FindKey(app.CameraKeys(), 0, frame);
            return key && key->eye[0] == 3.25f;
        }
        const auto* model = mdl::Mdl(app.ModelSlot(0));
        if (!model) return false;
        const auto* key = FindKey(model->boneKeys, bone, frame);
        return key && key->position[0] == 3.25f;
    };
    const auto markPositive = [&](bool selected) {
        if (global) {
            auto* const pool = app.CameraKeys();
            auto* const key = FindKey(pool, 0, 12);
            Check(key, "positive camera drag source is in the native pool");
            key->selected = selected;
            return key - pool;
        }
        auto* const pool = mdl::Mdl(app.SelectedModel())->boneKeys;
        auto* const key = FindKey(pool, bone, 12);
        Check(key, "positive bone drag source is in the native pool");
        key->allocated = selected;
        return key - pool;
    };
    const bool bulk = !global && _wgetenv(L"MMS_BULK_TIMELINE_HOST");
    app.CurrentFrame() = 12;
    setX(3.25f);
    if (global) {
        Command(app, 452);
    } else {
        // Prime the live timeline once. No paint, seek or mouse event may
        // repair the cached marker between Enter and the assertions.
        PanelPaint(&app);
        const int column = app.CurrentFrame() - app.state.timelineStartFrame;
        Check(column >= 0 && column < MainPanelLayout(&app, client.bottom).FrameColumns(app.SidebarWidth()),
            "Enter registration is visible in the current timeline");
        const auto marker = [&] {
            std::array<COLORREF, 121> pixels{};
            for (int i = 0; i < 121; ++i)
                pixels[i] = GetPixel(app.PanelDC(), 95 + 13 * column + i % 11, 17 + 14 * row + i / 11);
            return pixels;
        };
        const auto before = marker();
        Check(!app.state.rowHitBone[200 * column + row], "Enter starts with an empty timeline cell");
        app.state.enterKeyState = 1;
        app.state.menuKeyState = 0;
        PumpEnterRegisterFrame(&app, window, true);
        app.state.enterKeyState = 0;
        Check(app.CurrentFrame() == 12 && hasPositive(12), "Enter registers without moving the playhead");
        auto* pool = mdl::Mdl(app.SelectedModel())->boneKeys;
        Check(app.state.rowHitBone[200 * column + row] == FindKey(pool, bone, 12) - pool &&
            marker() != before, "Enter immediately paints the registered bone marker and updates hit testing");
        const auto button = GetDlgItem(window, 423);
        Check(button && IsWindowEnabled(button), "timeline delete button is available");
        SendMessageW(button, BM_CLICK, 0, 0);
        Check(!hasPositive(12) && !app.state.rowHitBone[200 * column + row] && marker() == before,
            "clicking Delete immediately clears the key and its marker");
        Command(app, 400);
        Check(hasPositive(12) && app.state.rowHitBone[200 * column + row] && marker() != before,
            "Undo restores the key and marker at the same frame");
        Command(app, 401);
        Check(!hasPositive(12) && !app.state.rowHitBone[200 * column + row] && marker() == before,
            "Redo clears the key and marker at the same frame");
        Command(app, 400);
        if (bulk) {
            // Add a long off-screen run to the same native track. Keep it
            // unmarked until the independent earlier deletion is complete.
            for (int frame = 100; frame < 356; ++frame) {
                app.CurrentFrame() = frame;
                setX(3.25f);
                SendMessageW(window, WM_COMMAND, 500, 0);
            }
            app.CurrentFrame() = 12;
            auto* keys = mdl::Mdl(app.SelectedModel())->boneKeys;
            for (auto i = keys[bone].next; i; i = keys[i].next) keys[i].allocated = 0;
            Check(hasPositive(100) && hasPositive(355), "seed the off-screen native run for full timeline drag");
        }
        Check(history.Reset() == MMS_OK, "start the mixed drag after the registration round trip");
    }
    Check(hasPositive(12), "register positive drag source through the real control");
    markPositive(false);
    app.CurrentFrame() = 0;
    setX(7.5f);
    Check(registerSigned(-10), "register signed drag source");
    Check(registerSigned(-30) && nf::SelectCell(&app, -30, row, false),
        "select a separate earlier timeline edit");
    Command(app, 423);
    Check(!hasSigned(-30) && history.UndoCount() == 1,
        "ordinary key deletion creates the earlier entry in the same journal");

    Check(nf::SelectCell(&app, -10, row, false), "select signed half of mixed drag");
    const auto positiveIndex = markPositive(true);
    if (bulk) {
        auto* keys = mdl::Mdl(app.SelectedModel())->boneKeys;
        int count = 0;
        for (auto i = keys[bone].next; i; i = keys[i].next) {
            keys[i].allocated = 1;
            ++count;
        }
        Check(count == 257, "select every positive key in the model drag track");
    }
    constexpr int scroll = -13;
    app.state.timelineStartFrame = scroll;
    app.SceneModified() = 0;
    const auto layout = MainPanelLayout(&app, client.bottom);
    const auto column = [](int frame) { return frame - scroll; };
    Check(column(16) < layout.FrameColumns(app.SidebarWidth()), "both drag paths fit the real timeline width");
    const auto pointer = [&](UINT message, WPARAM buttons, int offset) {
        const int x = layout.Pixels(6) + layout.Pixels(100 + 13 * column(-10 + offset) - 6);
        SendMessageW(window, message, buttons, MAKELPARAM(x, layout.GridTop() + layout.Pixels(22 + 14 * row)));
    };
    const auto hit = [&](int frame) {
        return global ? app.state.rowHitBand0[column(frame)] : app.state.rowHitBone[200 * column(frame) + row];
    };
    const auto preview = [&] {
        PanelPaint(&app);
        pointer(WM_LBUTTONDOWN, MK_LBUTTON, 0);
        Check(GetCapture() == window && nf::BoundDragActive(&app) && nf::NativeDragOffset(&app) == 0 &&
            hasSigned(-10) && hasPositive(12) && history.UndoCount() == 1 &&
            !app.SceneModified(), "ordinary key press captures both halves without publication");
        pointer(WM_MOUSEMOVE, MK_LBUTTON, 3);
        Check(nf::NativeDragOffset(&app) == 3 && nf::CellSelected(&app, -7, row) &&
            hasPositive(12) && !hasPositive(15) && hasSigned(-10) && !hasSigned(-7) && history.UndoCount() == 1 &&
            !app.SceneModified(), "ordinary mouse motion changes private preview while both key stores remain live at source");
        if (hit(15) != positiveIndex || hit(12) == positiveIndex)
            std::printf("preview map: frame origin %d, %d visible slots, native index %td, source %d, preview %d\n",
                app.state.timelineStartFrame, layout.FrameColumns(app.SidebarWidth()), positiveIndex, hit(12), hit(15));
        Check(hit(15) == positiveIndex && hit(12) != positiveIndex, "real timeline hit map follows the positive preview");
    };

    for (const UINT interruption : {WM_CANCELMODE, WM_CAPTURECHANGED}) {
        preview();
        if (interruption == WM_CANCELMODE) SendMessageW(window, interruption, 0, 0);
        else ReleaseCapture();
        pointer(WM_LBUTTONUP, 0, 4);
        Check(!GetCapture() && !nf::BoundDragActive(&app) && nf::NativeDragOffset(&app) == 0 &&
            nf::CellSelected(&app, -10, row) && hasPositive(12) &&
            history.UndoCount() == 1 && !app.SceneModified(), "cancel and capture loss discard the preview and stale release");
    }

    preview();
    pointer(WM_LBUTTONUP, 0, 4);
    const auto moved = [&] {
        return hasPositive(16) && !hasPositive(12) && hasSigned(-6) && !hasSigned(-10) &&
            (!bulk || (hasPositive(104) && hasPositive(359) && !hasPositive(100)));
    };
    Check(moved() && history.UndoCount() == 2 && !GetCapture() && !nf::BoundDragActive(&app) && app.SceneModified(),
        "release uses its own pointer and commits one native entry for both frame signs");
    Command(app, 400);
    Check(hasPositive(12) && hasSigned(-10) && !hasSigned(-30) &&
        history.UndoCount() == 1 && history.RedoCount() == 1, "first Undo restores drag only");
    Command(app, 400);
    Check(hasSigned(-30) && !history.UndoCount() && history.RedoCount() == 2,
        "second Undo restores earlier shared deletion");
    Command(app, 401);
    Check(!hasSigned(-30) && hasSigned(-10) && history.UndoCount() == 1,
        "first Redo reapplies the earlier edit");
    Command(app, 401);
    Check(moved() && history.UndoCount() == 2 && !history.RedoCount(), "second Redo reapplies the mixed drag");
    Reopen(app, history, global ? L"ordinary-timeline-drag.pmm" : L"ordinary-model-timeline-drag.pmm");
    Check(moved() && !hasSigned(-30), "PMM round trip preserves both moved signed keys");
    if (!global && !bulk) {
        SignedBoneRateRoundTrip(app, history, bone);
        // The movable test bone has a parent selector. Use the local root
        // for the independent sampleBone cross-check on both model formats.
        PositiveBoneCurveRoundTrip(app, history, 0);
    }
    std::puts(global ? "PASS ordinary mixed-sign camera HWND drag, cancellation, history and PMM" :
        "PASS ordinary mixed-sign model bone HWND drag, cancellation, history and PMM");
}

void CrossZeroLight(MMDApp& app, plugins::SharedHistory& history) {
    namespace nf = negative_frames;
    using Light = std::array<float, 6>;
    constexpr Light zero{-.5f, -1.f, .5f, .5f, .625f, .75f};
    constexpr Light left{-.75f, -.25f, .125f, .125f, .25f, .375f};
    constexpr Light moving{.25f, -.75f, -.125f, .75f, .25f, .875f};
    constexpr Light right{.5f, -.375f, .875f, .25f, .75f, .5f};
    constexpr int row = 1;
    constexpr int scroll = -13;
    ChooseTimeline(app, true);
    const auto window = app.MainWindow();
    RECT client{};
    Check(GetClientRect(window, &client) && client.right > 640, "real host can display the cross-zero light fixture");
    app.SidebarWidth() = 640;
    app.SidebarRatio() = static_cast<float>(640.0 / client.right);
    HandleWindowSize(&app);

    const auto registerLight = [&](int frame, const Light& value) {
        SeekTimeline(app, frame);
        std::copy_n(value.begin(), 3, app.LightDirection());
        std::copy_n(value.begin() + 3, 3, app.LightColor());
        Command(app, 468);
    };
    const auto data = [](const float* direction, const float* color) {
        Light result{};
        std::copy_n(direction, 3, result.begin());
        std::copy_n(color, 3, result.begin() + 3);
        return result;
    };
    const auto positive = [&](int frame) { return FindKey(app.LightKeys(), 0, unsigned(frame)); };
    const auto rootAndSequence = [&](int selectedPositive) {
        const auto* keys = app.LightKeys();
        const auto* tail = positive(7);
        const auto* selected = selectedPositive > 0 ? positive(selectedPositive) : nullptr;
        const auto capacity = mdl::KeyPoolCapacity(keys);
        const auto occupied = std::count_if(keys + 1, keys + capacity, [](const auto& key) { return key.frame != 0; });
        if (keys[0].frame || keys[0].previous || keys[0].selected || data(keys[0].direction, keys[0].color) != zero ||
            !tail || tail->frame != 7 || tail->next || tail->selected || data(tail->direction, tail->color) != right ||
            occupied != (selectedPositive ? 2 : 1)) return false;
        if (!selectedPositive) return keys[0].next == tail - keys && tail->previous == 0;
        return selected && selected->selected && !selected->previous && keys[0].next == selected - keys &&
            selected->next == tail - keys && tail->previous == selected - keys && data(selected->direction, selected->color) == moving;
    };
    const auto signedBytes = [&] {
        pmm_extension::Document document;
        nf::Capture(app, document);
        const auto* entry = pmm_extension::Find(document, nf::kPmmKey);
        return entry ? entry->value : std::vector<std::uint8_t>{};
    };
    const auto expectLiveLight = [&](int frame, const Light& value) {
        const int playhead = app.CurrentFrame();
        SeekTimeline(app, frame);
        Check(data(app.LightDirection(), app.LightColor()) == value, "real seek restores all six original light values");
        SeekTimeline(app, playhead);
    };
    const auto column = [](int frame) { return frame - scroll; };
    const auto pointer = [&](UINT message, WPARAM buttons, int frame) {
        const auto layout = MainPanelLayout(&app, client.bottom);
        const int x = layout.Pixels(6) + layout.Pixels(100 + 13 * column(frame) - 6);
        const int y = layout.GridTop() + layout.Pixels(22 + 14 * row);
        SendMessageW(window, message, buttons, MAKELPARAM(x, y));
    };
    const auto hoverTarget = [&](int frame) {
        const auto index = app.state.rowHitBand1[column(frame)];
        return index > 0 || nf::CellSelected(&app, frame, row);
    };
    const auto press = [&](int frame, std::size_t undo) {
        app.state.timelineStartFrame = scroll;
        app.SceneModified() = 0;
        PanelPaint(&app);
        pointer(WM_LBUTTONDOWN, MK_LBUTTON, frame);
        Check(GetCapture() == window && nf::BoundDragActive(&app) && nf::NativeDragOffset(&app) == 0 &&
            history.UndoCount() == undo && !app.SceneModified(), "real light marker captures a private drag");
    };
    const auto preview = [&](int start, int requested, int effective, int positiveSource,
                             const std::vector<std::uint8_t>& liveNegative, std::size_t undo) {
        pointer(WM_MOUSEMOVE, MK_LBUTTON, requested);
        const int previewOffset = nf::NativeDragOffset(&app);
        if (previewOffset != effective - start)
            std::printf("light drag start=%d requested=%d expected=%d actual target=%d\n",
                start, requested, effective, start + previewOffset);
        Check(previewOffset == effective - start && hoverTarget(effective) && !hoverTarget(start) &&
            rootAndSequence(positiveSource) && signedBytes() == liveNegative && history.UndoCount() == undo &&
            app.CurrentFrame() == 0 && !app.SceneModified(), "cross-zero preview follows the allowed cell and neither native nor signed store publishes");
    };

    registerLight(0, zero);
    registerLight(-3, left);
    registerLight(2, moving);
    registerLight(7, right);
    SeekTimeline(app, 0);
    nf::SelectCell(&app, 0, -999, false);
    auto* source = positive(2);
    auto* tail = positive(7);
    Check(source && tail, "positive native light source and fixed tail are registered");
    source->selected = 1;
    tail->selected = 0;
    app.LightKeys()[0].selected = 0;
    Check(history.Reset() == MMS_OK && rootAndSequence(2), "only the frame-two light marker is selected at the start");
    history.Collect();
    const auto fixedNegative = signedBytes();
    Check(!fixedNegative.empty() && nf::Count(&app) == 1 && nf::Earliest(&app) == -3 &&
        !nf::CellSelected(&app, -3, row), "seed an unselected fixed negative light boundary");

    for (const UINT interruption : {WM_CANCELMODE, WM_CAPTURECHANGED}) {
        press(2, 0);
        preview(2, 0, 1, 2, fixedNegative, 0);
        preview(2, -5, -2, 2, fixedNegative, 0);
        if (interruption == WM_CANCELMODE) {
            const auto columns = MainPanelLayout(&app, client.bottom).FrameColumns(app.SidebarWidth());
            Check(columns > 2, "negative-only timeline can display the preview frame");
            app.state.timelineStartFrame = -columns;
            PanelPaint(&app);
            Check(app.state.rowHitBand1[columns - 2] == source - app.LightKeys() &&
                nf::NativeDragOffset(&app) == -4 && rootAndSequence(2) && signedBytes() == fixedNegative &&
                !history.UndoCount() && !app.SceneModified(),
                "real native light preview is painted in an entirely negative viewport without publishing");
            app.state.timelineStartFrame = scroll;
        }
        if (interruption == WM_CANCELMODE) SendMessageW(window, interruption, 0, 0);
        else ReleaseCapture();
        pointer(WM_LBUTTONUP, 0, -5);
        Check(!GetCapture() && !nf::BoundDragActive(&app) && rootAndSequence(2) && signedBytes() == fixedNegative &&
            !history.UndoCount() && !app.SceneModified(), "cancel and capture loss leave both source stores and their selection intact");
    }

    press(2, 0);
    preview(2, 0, 1, 2, fixedNegative, 0);
    pointer(WM_LBUTTONUP, 0, -5);
    const auto negativeResult = [&] {
        return !positive(2) && rootAndSequence(0) && nf::Count(&app) == 2 && nf::Earliest(&app) == -3 &&
            nf::CellSelected(&app, -2, row) && !nf::CellSelected(&app, -3, row);
    };
    Check(negativeResult() && history.UndoCount() == 1 && !history.RedoCount() && !GetCapture() && app.SceneModified(),
        "positive-to-negative release clamps before the fixed -3 key and commits one selected light key");
    expectLiveLight(-3, left);
    expectLiveLight(-2, moving);
    const auto twoNegative = signedBytes();
    Command(app, 400);
    Check(rootAndSequence(2) && signedBytes() == fixedNegative && !history.UndoCount() && history.RedoCount() == 1,
        "one Undo restores the positive record, chain and selection");
    Command(app, 401);
    Check(negativeResult() && signedBytes() == twoNegative && history.UndoCount() == 1 && !history.RedoCount(),
        "one Redo restores the negative record and selection");
    Reopen(app, history, L"ordinary-light-cross-zero-negative.pmm");
    Check(negativeResult() && signedBytes() == twoNegative, "PMM restores the converted negative light with its selection and fixed keys");
    expectLiveLight(-2, moving);

    press(-2, 0);
    preview(-2, 0, -1, 0, twoNegative, 0);
    preview(-2, 4, 4, 0, twoNegative, 0);
    pointer(WM_LBUTTONUP, 0, 9);
    const auto positiveResult = [&] {
        return rootAndSequence(6) && nf::Count(&app) == 1 && nf::Earliest(&app) == -3 && signedBytes() == fixedNegative;
    };
    Check(positiveResult() && history.UndoCount() == 1 && !history.RedoCount() && !GetCapture() && app.SceneModified(),
        "negative-to-positive release keeps an original native light record and clamps before the fixed +7 key");
    Command(app, 400);
    Check(negativeResult() && signedBytes() == twoNegative && !history.UndoCount() && history.RedoCount() == 1,
        "one Undo restores the selected negative record after the reverse conversion");
    Command(app, 401);
    Check(positiveResult() && history.UndoCount() == 1 && !history.RedoCount(), "one Redo restores the selected positive native record");
    Reopen(app, history, L"ordinary-light-cross-zero-positive.pmm");
    Check(positiveResult(), "PMM restores the original light sample, root, neighbours and selection after crossing back");
    expectLiveLight(-3, left);
    expectLiveLight(6, moving);
    std::puts("PASS ordinary native light crosses zero in both directions with private HWND preview, history and PMM");
}

void CrossZeroEnvironment(MMDApp& app, plugins::SharedHistory& history) {
    namespace nf = negative_frames;
    using Payload = std::array<double, 6>;
    using Frames = std::array<int, 3>;
    constexpr std::array<Payload, 3> roots{{
        {-.5, -1, .5, .5, .625, .75}, {1, .0625}, {9.5, 0, -1, 0, 17, 0},
    }};
    constexpr std::array<Payload, 3> moving{{
        {.25, -.75, -.125, .75, .25, .875}, {2, 1.125}, {4.75, .25, -.5, .75, 16777217, 1},
    }};
    constexpr Payload shadowBoundary{0, .015625};
    constexpr Payload gravityBoundary{7.5, -.5, -.25, .125, 79, 0};
    constexpr Frames start{2, 3, 4};
    constexpr Frames negative{-6, -5, -4};
    constexpr Frames positive{5, 6, 7};
    constexpr Frames none{};
    constexpr int scroll = -13;

    ChooseTimeline(app, true);
    const auto window = app.MainWindow();
    RECT client{};
    Check(GetClientRect(window, &client) && client.right > 640, "real host can display the mixed environment timeline");
    app.SidebarWidth() = 640;
    app.SidebarRatio() = static_cast<float>(640.0 / client.right);
    HandleWindowSize(&app);

    const auto lightValue = [](const float* dir, const float* rgb) {
        return Payload{dir[0], dir[1], dir[2], rgb[0], rgb[1], rgb[2]};
    };
    const auto rawValue = [&](const auto& key) -> Payload {
        using Key = std::decay_t<decltype(key)>;
        if constexpr (std::is_same_v<Key, mdl::LightKey>) return lightValue(key.direction, key.color);
        else if constexpr (std::is_same_v<Key, mdl::SelfShadowKey>) return {double(key.mode), key.distance};
        else return {key.acceleration, key.direction[0], key.direction[1], key.direction[2], double(key.noise), double(key.noiseEnabled)};
    };
    const auto liveValue = [&](int track) -> Payload {
        if (track == 0) return lightValue(app.LightDirection(), app.LightColor());
        if (track == 1) return {double(app.SelfShadowMode()), app.ShadowDistance()};
        const auto* dir = app.GravityDirection();
        return {app.GravityMagnitude(), dir[0], dir[1], dir[2], double(app.GravityNoise()), double(app.GravityNoiseEnabled())};
    };
    const auto registerKey = [&](int track, int frame, const Payload& value) {
        SeekTimeline(app, frame);
        if (track == 0) {
            std::copy_n(value.begin(), 3, app.LightDirection());
            std::copy_n(value.begin() + 3, 3, app.LightColor());
            Command(app, 468);
        } else if (track == 1) {
            mdl::ShadowClipboardRecord record{};
            record.mode = static_cast<std::uint8_t>(value[0]);
            record.distance = static_cast<float>(value[1]);
            Check(RegisterSelfShadowKey(&app, &record), "register native self-shadow through the existing registrar");
        } else {
            mdl::GravityClipboardRecord record{};
            record.acceleration = static_cast<float>(value[0]);
            std::copy_n(value.begin() + 1, 3, record.direction);
            record.noise = static_cast<std::int32_t>(value[4]);
            record.noiseEnabled = static_cast<std::uint8_t>(value[5]);
            Check(RegisterGravityKey(&app, &record), "register native gravity through the existing registrar");
        }
    };
    const auto native = [&](const Frames& selected) {
        const auto track = [&](const auto* pool, unsigned family, unsigned tailFrame, const Payload& tailValue) {
            const auto* movingKey = selected[family] ? FindKey(pool, 0, unsigned(selected[family])) : nullptr;
            const auto* tail = tailFrame ? FindKey(pool, 0, tailFrame) : nullptr;
            const auto occupied = std::count_if(pool + 1, pool + mdl::KeyPoolCapacity(pool), [](const auto& key) { return key.frame != 0; });
            if (pool[0].selected || pool[0].frame || pool[0].previous || rawValue(pool[0]) != roots[family] ||
                occupied != int(bool(selected[family])) + int(bool(tailFrame))) return false;
            if (selected[family] && (!movingKey || !movingKey->selected || movingKey->previous || rawValue(*movingKey) != moving[family] ||
                movingKey->next != (tail ? tail - pool : 0))) return false;
            if (tailFrame && (!tail || tail->selected || tail->next || rawValue(*tail) != tailValue ||
                tail->previous != (movingKey ? movingKey - pool : 0))) return false;
            return pool[0].next == (movingKey ? movingKey - pool : tail ? tail - pool : 0);
        };
        return track(app.LightKeys(), 0, 0, {}) && track(app.ShadowKeys(), 1, 0, {}) &&
            track(app.GravityKeys(), 2, 8, gravityBoundary);
    };
    const auto signedBytes = [&] {
        pmm_extension::Document document;
        nf::Capture(app, document);
        const auto* entry = pmm_extension::Find(document, nf::kPmmKey);
        return entry ? entry->value : std::vector<std::uint8_t>{};
    };
    const auto signedSelection = [&] {
        if (nf::Count(&app) != 4 || nf::CellSelected(&app, -6, 2)) return false;
        for (int i = 0; i < 3; ++i) if (!nf::CellSelected(&app, negative[i], i + 1)) return false;
        return true;
    };
    const auto inspectPose = [&](int track, int frame, const Payload& value) {
        SeekTimeline(app, frame);
        const auto actual = liveValue(track);
        if (actual != value)
            std::printf("environment track %d at %d: got [%.10g %.10g %.10g %.10g %.10g %.10g]\n",
                track, frame, actual[0], actual[1], actual[2], actual[3], actual[4], actual[5]);
        Check(actual == value, "real seek reconstructs every channel of the environment key exactly");
    };
    const auto map = [&](int track) {
        return track == 0 ? app.state.rowHitBand1 : track == 1 ? app.state.rowHitBand2 : app.state.rowHitBand3;
    };
    const auto pointer = [&](UINT message, WPARAM buttons, int frame) {
        const auto layout = MainPanelLayout(&app, client.bottom);
        const int x = layout.Pixels(6) + layout.Pixels(100 + 13 * (frame - scroll) - 6);
        SendMessageW(window, message, buttons, MAKELPARAM(x, layout.GridTop() + layout.Pixels(36)));
    };
    const auto press = [&](int frame) {
        app.state.timelineStartFrame = scroll;
        app.SceneModified() = 0;
        PanelPaint(&app);
        pointer(WM_LBUTTONDOWN, MK_LBUTTON, frame);
        Check(GetCapture() == window && nf::BoundDragActive(&app) && !nf::NativeDragOffset(&app) &&
            !history.UndoCount() && !app.SceneModified(), "real environment marker captures one grouped private drag");
    };
    const auto preview = [&](const Frames& from, int requested, int offset, const Frames& nativeFrames,
                             const std::vector<std::uint8_t>& savedNegative) {
        pointer(WM_MOUSEMOVE, MK_LBUTTON, requested);
        const int actual = nf::NativeDragOffset(&app);
        if (actual != offset) std::printf("group preview from %d to %d wants offset %d, got %d\n", from[0], requested, offset, actual);
        bool marks = true;
        for (int i = 0; i < 3; ++i) {
            const int target = from[i] + offset;
            marks &= (map(i)[target - scroll] > 0 || nf::CellSelected(&app, target, i + 1)) &&
                map(i)[from[i] - scroll] <= 0 && !nf::CellSelected(&app, from[i], i + 1);
        }
        Check(actual == offset && marks && native(nativeFrames) && signedBytes() == savedNegative &&
            app.CurrentFrame() == 0 && !history.UndoCount() && !app.SceneModified(),
            "all three previews share the allowed offset and leave both live stores untouched");
    };

    SeekTimeline(app, -6);
    app.SelfShadowMode() = int(shadowBoundary[0]);
    app.ShadowDistance() = float(shadowBoundary[1]);
    Check(nf::RegisterGlobal(&app, nf::Global::Shadow, -6), "register the fixed shadow anchor in the signed store");
    registerKey(2, 8, gravityBoundary);
    for (int i = 0; i < 3; ++i) {
        registerKey(i, 0, roots[i]);
        registerKey(i, start[i], moving[i]);
    }
    SeekTimeline(app, 0);
    nf::SelectCell(&app, 0, -999, false);
    app.LightKeys()[0].selected = app.ShadowKeys()[0].selected = app.GravityKeys()[0].selected = 0;
    const auto mark = [](auto* pool, unsigned frame, bool selected) {
        auto* key = FindKey(pool, 0, frame);
        Check(key, "fixture source or boundary exists in its native pool");
        key->selected = selected;
    };
    mark(app.LightKeys(), 2, true);
    mark(app.ShadowKeys(), 3, true);
    mark(app.GravityKeys(), 4, true);
    mark(app.GravityKeys(), 8, false);
    Check(history.Reset() == MMS_OK && native(start) && nf::Count(&app) == 1 &&
        !nf::CellSelected(&app, -6, 2), "mark +2 light, +3 shadow and +4 gravity and keep both bounds fixed");
    history.Collect();
    const auto fixedNegative = signedBytes();

    for (const UINT interruption : {WM_CANCELMODE, WM_CAPTURECHANGED}) {
        press(start[0]);
        preview(start, -2, -1, start, fixedNegative);
        preview(start, -9, -8, start, fixedNegative);
        if (interruption == WM_CANCELMODE) {
            const auto columns = MainPanelLayout(&app, client.bottom).FrameColumns(app.SidebarWidth());
            Check(columns > 6, "negative-only environment view covers the three target cells");
            app.state.timelineStartFrame = -columns;
            PanelPaint(&app);
            Check(map(0)[columns - 6] == FindKey(app.LightKeys(), 0, 2) - app.LightKeys() &&
                map(1)[columns - 5] == FindKey(app.ShadowKeys(), 0, 3) - app.ShadowKeys() &&
                map(2)[columns - 4] == FindKey(app.GravityKeys(), 0, 4) - app.GravityKeys() &&
                native(start) && signedBytes() == fixedNegative && !app.SceneModified(),
                "all three native markers are painted in the entirely negative viewport");
            app.state.timelineStartFrame = scroll;
            SendMessageW(window, interruption, 0, 0);
        } else ReleaseCapture();
        pointer(WM_LBUTTONUP, 0, -9);
        Check(!GetCapture() && !nf::BoundDragActive(&app) && native(start) && signedBytes() == fixedNegative &&
            !history.UndoCount() && !app.SceneModified(), "cancel and lost capture restore the complete environment selection");
    }

    press(start[0]);
    preview(start, -2, -1, start, fixedNegative);
    pointer(WM_LBUTTONUP, 0, -9);
    Check(native(none) && signedSelection() && history.UndoCount() == 1 && !history.RedoCount() &&
        !GetCapture() && app.SceneModified(), "one release crosses all three tracks together and the fixed shadow limits their offset");
    for (int i = 0; i < 3; ++i) inspectPose(i, negative[i], moving[i]);
    inspectPose(1, -6, shadowBoundary);
    SeekTimeline(app, 0);
    const auto converted = signedBytes();
    Command(app, 400);
    Check(native(start) && signedBytes() == fixedNegative && !history.UndoCount() && history.RedoCount() == 1,
        "one Undo restores the three positive native keys, links and markers");
    Command(app, 401);
    Check(native(none) && signedSelection() && signedBytes() == converted && history.UndoCount() == 1 && !history.RedoCount(),
        "one Redo restores the three signed keys and their selection");
    Reopen(app, history, L"ordinary-cross-zero-environment-negative.pmm");
    Check(native(none) && signedSelection() && signedBytes() == converted,
        "PMM preserves all converted signed values, zero roots and selection");

    press(negative[0]);
    preview(negative, 0, 3, none, converted);
    preview(negative, 1, 7, none, converted);
    pointer(WM_LBUTTONUP, 0, 9);
    Check(native(positive) && nf::Count(&app) == 1 && !nf::CellSelected(&app, -6, 2) && signedBytes() == fixedNegative &&
        history.UndoCount() == 1 && !history.RedoCount() && !GetCapture() && app.SceneModified(),
        "one reverse release crosses all three tracks and keeps them before the gravity boundary");
    Command(app, 400);
    Check(native(none) && signedSelection() && signedBytes() == converted && history.RedoCount() == 1 && !history.UndoCount(),
        "one Undo recreates all three signed selections after reversing the move");
    Command(app, 401);
    Check(native(positive) && signedBytes() == fixedNegative && history.UndoCount() == 1 && !history.RedoCount(),
        "one Redo restores every native environment track and its selection");
    Reopen(app, history, L"ordinary-cross-zero-environment-positive.pmm");
    Check(native(positive) && signedBytes() == fixedNegative, "PMM preserves each restored native sequence and its full payload");
    for (int i = 0; i < 3; ++i) inspectPose(i, positive[i], moving[i]);
    inspectPose(1, -6, shadowBoundary);
    inspectPose(2, 8, gravityBoundary);
    const auto priorRevision = app.SceneRevision();
    const auto priorDirty = app.state.sceneModified;
    Check(!nf::CellSelected(&app, -6, 2) && !app.ShadowKeys()[0].selected,
          "the isolated negative shadow and zero root are initially unselected");
    Command(app, 239);
    Check(nf::CellSelected(&app, -6, 2) && app.ShadowKeys()[0].selected &&
          !app.GravityKeys()[0].selected && !app.LightKeys()[0].selected &&
          signedBytes() == fixedNegative && !history.UndoCount() && !history.RedoCount() &&
          app.SceneRevision() == priorRevision && app.state.sceneModified == priorDirty,
          "select all shadows includes negative and fixed frames without changing other families or history");
    std::puts("PASS ordinary mixed environment crosses zero in both directions through real HWND with history and PMM");
}

void CrossZeroCamera(MMDApp& app, plugins::SharedHistory& history) {
    namespace nf = negative_frames;
    using Camera = std::array<double, 11>;
    using Controls = std::array<std::uint8_t, 24>;
    using Frames = std::array<int, 3>;
    constexpr Camera root{.5, 10.25, -.75, .125, -.25, .0625, -32.0, 36, 0, -1, 0};
    constexpr Camera first{3.25, 8.5, 1.5, -.125, .25, .375, -24.5, 48, 1, 0, 1};
    constexpr Camera second{11.25, 12.5, -4.25, .375, -.5, .125, -14.25, 72, 0, 0, 0};
    constexpr Camera fixed{.75, 13.5, .25, .125, -.25, .5, -41.0, 32, 0, -1, 0};
    constexpr Controls firstCurve{16, 20, 28, 32, 36, 40, 6, 18, 30, 42, 54, 66,
                                  90, 92, 94, 96, 98, 100, 78, 84, 90, 96, 102, 108};
    constexpr Controls secondCurve{32, 20, 28, 32, 36, 40, 20, 18, 30, 42, 54, 66,
                                   95, 92, 94, 96, 98, 100, 36, 84, 90, 96, 102, 108};
    Controls movingFirst = firstCurve, movingSecond = secondCurve;
    constexpr float lamp = .875f;
    constexpr float fixedLight = .375f;
    constexpr Frames start{3, 8, 5}, negative{-8, -3, -6}, returned{8, 13, 10}, absent{};
    constexpr int scroll = -13;

    ChooseTimeline(app, true);
    Check(mdl::Mdl(app.ModelSlot(0))->boneCount > 1, "camera fixture has two real parent bones");
    const auto window = app.MainWindow();
    RECT client{};
    Check(GetClientRect(window, &client) && client.right > 640, "real host can display camera and light bands");
    app.SidebarWidth() = 640;
    app.SidebarRatio() = static_cast<float>(640.0 / client.right);
    HandleWindowSize(&app);
    const auto layout = MainPanelLayout(&app, client.bottom);
    Check(layout.FrameColumns(app.SidebarWidth()) > 14 - scroll, "camera gesture and both fixed neighbours fit on screen");

    const auto pose = [&]() -> Camera {
        return {app.CameraPositionAxis(0), app.CameraPositionAxis(1), app.CameraPositionAxis(2),
            app.CameraRotation()[0], app.CameraRotation()[1], app.CameraRotation()[2],
            app.CameraDistance(), app.CameraFov(), double(app.CameraPerspective()),
            double(app.CameraParentModel()), double(app.CameraParentBone())};
    };
    const auto payload = [](const mdl::CameraKey& key) -> Camera {
        return {key.eye[0], key.eye[1], key.eye[2], key.target[0], key.target[1], key.target[2],
            key.distance, double(key.fov), double(key.perspective), double(key.parentModel), double(key.parentBone)};
    };
    const auto controls = [](const mdl::CameraKey& key) {
        Controls result{};
        std::memcpy(result.data(), key.interpolation, result.size());
        return result;
    };
    const auto registerCamera = [&](int frame, const Camera& values, const Controls& curve) {
        SeekTimeline(app, frame);
        for (int axis = 0; axis < 3; ++axis) {
            app.CameraPositionAxis(axis) = float(values[axis]);
            app.CameraRotation()[axis] = float(values[axis + 3]);
        }
        app.CameraDistance() = float(values[6]);
        app.CameraFov() = float(values[7]);
        app.CameraPerspective() = std::uint8_t(values[8]);
        app.CameraParentModel() = int(values[9]);
        app.CameraParentBone() = int(values[10]);
        Command(app, 452);
        auto* key = frame ? FindKey(app.CameraKeys(), 0, unsigned(frame)) : app.CameraKeys();
        Check(key && payload(*key) == values, "camera registration preserves the raw pose and actual parent slot");
        std::memcpy(key->interpolation, curve.data(), curve.size());
    };
    const auto native = [&](const Frames& frames) {
        const auto matches = [&](const mdl::CameraKey* key, const Camera& values, const Controls& curve, bool marked) {
            return key && payload(*key) == values && controls(*key) == curve && bool(key->selected) == marked;
        };
        const auto* camera = app.CameraKeys();
        const auto* light = app.LightKeys();
        const auto* one = frames[0] ? FindKey(camera, 0, unsigned(frames[0])) : nullptr;
        const auto* two = frames[1] ? FindKey(camera, 0, unsigned(frames[1])) : nullptr;
        const auto* tail = FindKey(camera, 0, 14);
        const auto* moving = frames[2] ? FindKey(light, 0, unsigned(frames[2])) : nullptr;
        return matches(camera, root, secondCurve, false) && camera->frame == 0 && !camera->previous &&
            matches(tail, fixed, firstCurve, false) && !tail->next &&
            (frames[0] ? matches(one, first, movingFirst, true) && matches(two, second, movingSecond, true) &&
                         camera->next == one - camera && !one->previous && one->next == two - camera &&
                         two->previous == one - camera && two->next == tail - camera && tail->previous == two - camera
                       : camera->next == tail - camera && !tail->previous) &&
            !light->selected && (frames[2] ? moving && moving->selected && moving->color[0] == lamp &&
                light->next == moving - light && !moving->next : !light->next);
    };
    const auto signedCamera = [&] {
        std::vector<nf::RegisteredCameraKey> keys;
        nf::VisitRegisteredCameraKeys(app, &keys, [](void* output, const nf::RegisteredCameraKey& key) {
            static_cast<std::vector<nf::RegisteredCameraKey>*>(output)->push_back(key);
        });
        std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
        return keys;
    };
    const auto signedMatches = [&](bool preview = false, int unmarked = -1) {
        const auto keys = signedCamera();
        const auto matches = [&](int index, const Camera& values, const Controls& curve) {
            const auto& key = keys[index];
            return key.frame == negative[index] && key.selected == (index != unmarked) && key.nativeControls && !key.curveOverride &&
                key.interpolation == curve && key.values == values;
        };
        return keys.size() == 2 && matches(0, first, movingFirst) &&
            matches(1, second, movingSecond) && nf::Count(&app) == 4 &&
            (preview || nf::CellSelected(&app, negative[2], 1)) && !nf::CellSelected(&app, -7, 1);
    };
    const auto inspectNegative = [&] {
        SeekTimeline(app, negative[0]);
        Check(pose() == first, "negative seek reads the first camera pose and model bone parent");
        SeekTimeline(app, negative[1]);
        Check(pose() == second, "negative seek reads the second camera pose and its distinct parent bone");
        nf::EvaluateGlobals(&app, -5.5);
        // The second key's X controls are symmetric in time, so at u=1/2
        // its cubic Y uses Bernstein weights 1/8, 3/8, 3/8 and 1/8.
        const double easedX = (3.0 * (movingSecond[6] + movingSecond[18]) + 127.0) / (8 * 127.0);
        Check(std::abs(app.CameraPositionX() - (first[0] + (second[0] - first[0]) * easedX)) < .005 &&
            app.CameraPerspective() == 1 && app.CameraParentModel() == 0 && app.CameraParentBone() == 1,
            "fractional negative camera sample uses the incoming Bezier and left-key discrete channels");
        nf::EvaluateGlobals(&app, -1.5);
        Check(app.CameraPositionX() == (second[0] + root[0]) * .5 && app.CameraPerspective() == 0 &&
            app.CameraParentModel() == 0 && app.CameraParentBone() == 0,
            "the interval into frame zero keeps its linear timing and left parent");
        SeekTimeline(app, negative[2]);
        Check(app.LightColor()[0] == lamp, "mixed signed light arrives at the requested frame");
        SeekTimeline(app, -7);
        Check(app.LightColor()[0] == fixedLight, "fixed negative light survives mixed camera movement");
        SeekTimeline(app, 0);
        Check(pose() == root, "the native camera zero pose remains fixed");
    };

    SeekTimeline(app, -7);
    app.LightColor()[0] = fixedLight;
    Check(nf::RegisterGlobal(&app, nf::Global::Light, -7), "register fixed negative neighbour on the light band");
    SeekTimeline(app, start[2]);
    app.LightColor()[0] = lamp;
    Command(app, 468);
    auto* light = FindKey(app.LightKeys(), 0, start[2]);
    Check(light && light->color[0] == lamp, "register moving light through the ordinary command");
    registerCamera(0, root, secondCurve);
    registerCamera(start[0], first, firstCurve);
    registerCamera(start[1], second, secondCurve);
    registerCamera(14, fixed, firstCurve);
    SeekTimeline(app, 0);
    nf::SelectCell(&app, 0, -999, false);
    app.CameraKeys()[0].selected = 0;
    FindKey(app.CameraKeys(), 0, 14)->selected = 0;
    FindKey(app.CameraKeys(), 0, start[0])->selected = 1;
    FindKey(app.CameraKeys(), 0, start[1])->selected = 1;
    app.LightKeys()[0].selected = 0;
    FindKey(app.LightKeys(), 0, start[2])->selected = 1;
    Check(history.Reset() == MMS_OK && native(start) && nf::Count(&app) == 1,
        "two camera keys and one light key are marked above fixed zero and light anchors");
    history.Collect();
    const auto linearAvailable = [&] {
        const auto button = GetDlgItem(window, panel::kCurveLinearButton);
        return button && IsWindowEnabled(button);
    };
    SelectionReeval(&app);
    Check(linearAvailable(), "positive camera keys permit native presets before the first drag");

    const auto pointer = [&](UINT message, WPARAM buttons, int frame) {
        const int x = layout.Pixels(6) + layout.Pixels(100 + 13 * (frame - scroll) - 6);
        SendMessageW(window, message, buttons, MAKELPARAM(x, layout.GridTop() + layout.Pixels(22)));
    };
    const auto press = [&](int frame) {
        app.state.timelineStartFrame = scroll;
        app.SceneModified() = 0;
        PanelPaint(&app);
        pointer(WM_LBUTTONDOWN, MK_LBUTTON, frame);
        Check(GetCapture() == window && nf::BoundDragActive(&app) && !nf::NativeDragOffset(&app),
            "a real camera marker captures the grouped gesture");
    };
    const auto visible = [&](int frame, int row) {
        return (row ? app.state.rowHitBand1[frame - scroll] : app.state.rowHitBand0[frame - scroll]) > 0 ||
            nf::CellSelected(&app, frame, row);
    };
    press(start[0]);
    pointer(WM_MOUSEMOVE, MK_LBUTTON, 0);
    Check(nf::NativeDragOffset(&app) == -2, "the fixed camera zero rejects exactly the offset which lands on it");
    pointer(WM_MOUSEMOVE, MK_LBUTTON, -11);
    Check(nf::NativeDragOffset(&app) == -11 && visible(negative[0], 0) && visible(negative[1], 0) &&
        visible(negative[2], 1) && !visible(start[0], 0) && !visible(start[1], 0) && !visible(start[2], 1) &&
        native(start) && signedCamera().empty() && !history.UndoCount() && !app.SceneModified(),
        "camera and light preview share the light neighbour limit before either store changes");
    SendMessageW(window, WM_CANCELMODE, 0, 0);
    pointer(WM_LBUTTONUP, 0, -11);
    Check(!GetCapture() && !nf::BoundDragActive(&app) && native(start) && signedCamera().empty() &&
        !history.UndoCount() && !app.SceneModified(), "cancelling a cross-zero preview discards both tracks");
    press(start[0]);
    pointer(WM_LBUTTONUP, 0, -11);
    Check(native(absent) && signedMatches() && history.UndoCount() == 1 && !history.RedoCount() && !GetCapture(),
        "one release moves both camera Beziers, both parent bones and the light into signed storage");
    Check(linearAvailable(), "native UP keeps presets available for complete signed camera controls");
    inspectNegative();
    Command(app, 400);
    Check(native(start) && signedCamera().empty() && nf::Count(&app) == 1 &&
        !history.UndoCount() && history.RedoCount() == 1, "one Undo restores both native bands");
    Command(app, 401);
    Check(native(absent) && signedMatches() && history.UndoCount() == 1 && !history.RedoCount(),
        "one Redo restores the signed controls, values and markers");

    // Select one camera key at a time without disturbing the light. The
    // second X handle on -3 has no writable neighbor across zero. Editing
    // -8 next mirrors onto the first handle of -3 in the same undo step.
    const auto editSigned = [&](int unmarked, unsigned y) {
        Check(nf::SelectCell(&app, negative[unmarked], 0, true) && signedMatches(false, unmarked),
            "only the requested camera key and unrelated light stay marked");
        SelectionReeval(&app);
        const auto beforeFirst = movingFirst, beforeSecond = movingSecond;
        const auto undo = history.UndoCount();
        const auto edit = [&] {
            std::wstring error;
            Check(plugins::CommitRateHandle(app, true, UINT32_MAX, 0, 2, true, 95, y, error),
                "submit a linked camera X handle through the ordinary curve command");
            FlushObjectUi(&app);
        };
        edit();
        if (unmarked == 0) {
            movingSecond[18] = std::uint8_t(y);
        } else {
            movingFirst[12] = 95;
            movingFirst[18] = std::uint8_t(y);
            movingSecond[6] = std::uint8_t(127 - y);
        }
        const auto afterFirst = movingFirst, afterSecond = movingSecond;
        const auto edited = [&] {
            return native(absent) && signedMatches(false, unmarked) && app.CurrentFrame() == 0 &&
                pose() == root && history.UndoCount() == undo + 1 && !history.RedoCount();
        };
        Check(edited(), "signed handle and its eligible mirror change only the expected X bytes");
        edit();
        Check(edited(), "resubmitting an unchanged signed handle does not create history");
        Command(app, 400);
        movingFirst = beforeFirst;
        movingSecond = beforeSecond;
        Check(native(absent) && signedMatches(false, unmarked) && history.UndoCount() == undo &&
            history.RedoCount() == 1, "one Undo restores both signed curves and retains the current marks");
        Command(app, 401);
        movingFirst = afterFirst;
        movingSecond = afterSecond;
        Check(edited(), "one Redo restores the signed handle and mirror without touching zero");
        Check(nf::SelectCell(&app, negative[unmarked], 0, true) && signedMatches(),
            "restore the camera pair and light for the next operation");
        SelectionReeval(&app);
        inspectNegative();
    };
    editSigned(0, 92);
    editSigned(1, 80);
    Reopen(app, history, L"ordinary-cross-zero-camera-negative.pmm");
    Check(native(absent) && signedMatches(), "negative PMM round trip restores native camera control bytes and marks");
    inspectNegative();

    Check(nf::SelectCell(&app, negative[0], 0, true), "mark only the right camera and the unrelated light");
    SelectionReeval(&app);
    const auto base = SignedHandle(app, 4, -8, -3);
    nf::EvaluateGlobals(&app, -5.5);
    const auto sampled = pose();
    SeekTimeline(app, 0);
    const auto gesture = [&](bool cancel) {
        SelectionReeval(&app);
        const auto* plot = interpolation_ui::Current(&app);
        Check(plot && plot->axis == 4 && plot->xMin == -8, "the signed rotation reached the native bitmap");
        const auto pixel = plot->controls[0].design;
        const auto rect = BottomCurveRect(&app, client.bottom);
        const int x = rect.left + MulDiv(pixel.x, rect.right - rect.left - 1, 127);
        const int y = rect.top + MulDiv(pixel.y, rect.bottom - rect.top - 1, 127);
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x + 5, y + 9));
        Check(GetCapture() == window && signedMatches(false, 0) && !history.UndoCount(),
              "camera Value drag has capture and leaves registered rows unchanged");
        if (cancel) SendMessageW(window, WM_CANCELMODE, 0, 0);
        SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x + 5, y + 9));
        FlushObjectUi(&app);
        Check(!GetCapture() && history.UndoCount() == (cancel ? 0 : 1),
              "cancel or release the native signed camera drag once");
    };
    gesture(true);
    Check(signedMatches(false, 0), "cancel does not change a single camera byte");
    gesture(false);
    const auto edited = SignedHandle(app, 4, -8, -3);
    Check(edited.controls[0].x != base.controls[0].x && edited.controls[0].y != base.controls[0].y &&
          edited.controls[1].y == base.controls[1].y && edited.weights[1] == base.weights[1] &&
          signedCamera()[1].curveOverride && native(absent), "edit only the signed Y rotation control");
    nf::EvaluateGlobals(&app, -5.5);
    auto result = pose();
    const auto editedPose = result;
    Check(result[4] != sampled[4], "native Y-axis rotation changes the fractional negative pose");
    result[4] = sampled[4];
    Check(result == sampled, "the other angles, parent, translations, distance and FOV stay exact");
    SeekTimeline(app, 0);
    const auto authoredProject = std::filesystem::absolute(L"ordinary-signed-camera-value.pmm");
    Check(SaveSceneCopy(&app, authoredProject.c_str()), "save signed rotation without resetting the ordinary journal");
    Command(app, 400);
    Check(nf::SelectCell(&app, negative[0], 0, true) && signedMatches() && !history.UndoCount(),
          "undo recovers both native curves before cross-zero movement");
    Check(curve_host::ApplyEditorOptions(app, {MMS_UI_CURVE_RATE, 0, MMS_UI_CURVE_AXIS_AUTO, 0}) == MMS_OK,
          "return to camera timing");
    std::puts("PASS signed camera Value native drag, cancel, fractional rotation and exact other lanes");

    press(negative[0]);
    pointer(WM_MOUSEMOVE, MK_LBUTTON, 11);
    Check(nf::NativeDragOffset(&app) == 16 && visible(returned[0], 0) && visible(returned[1], 0) &&
        visible(returned[2], 1) && native(absent) && signedMatches(true) && !visible(negative[2], 1) &&
        !history.UndoCount() && !app.SceneModified(),
        "positive preview shares the limit from the fixed camera neighbour");
    pointer(WM_LBUTTONUP, 0, 11);
    Check(native(returned) && signedCamera().empty() && nf::Count(&app) == 1 &&
        history.UndoCount() == 1 && !history.RedoCount(), "one reverse release restores both bands with exact native values");
    Check(linearAvailable(), "native UP keeps presets available after the reverse move");
    Command(app, 400);
    Check(native(absent) && signedMatches() && !history.UndoCount() && history.RedoCount() == 1,
        "one Undo reconstructs the signed camera and light keys after reverse migration");
    Command(app, 401);
    Check(native(returned) && signedCamera().empty() && nf::Count(&app) == 1 &&
        history.UndoCount() == 1 && !history.RedoCount(), "one Redo restores the positive camera and light");
    Reopen(app, history, L"ordinary-cross-zero-camera-positive.pmm");
    Check(native(returned) && signedCamera().empty() && nf::Count(&app) == 1,
        "positive PMM round trip preserves camera controls, live parent slots, marks and fixed neighbours");
    SeekTimeline(app, returned[0]);
    Check(pose() == first, "ordinary seek gives the restored positive camera pose and parent bone");
    SeekTimeline(app, returned[1]);
    Check(pose() == second, "ordinary seek gives the second restored positive camera pose and parent bone");
    SeekTimeline(app, returned[2]);
    Check(app.LightColor()[0] == lamp, "ordinary seek gives the restored positive light payload");
    std::puts("PASS ordinary mixed camera and light cross zero both ways with native Beziers, parents, history and PMM");

    Check(LoadSceneFile(authoredProject.c_str()), "open the project saved before signed rotation undo");
    FlushObjectUi(&app);
    ChooseTimeline(app, true);
    const auto reopened = SignedHandle(app, 4, -8, -3);
    const auto rows = signedCamera();
    Check(!history.UndoCount() && !history.RedoCount() && rows.size() == 2 && rows[1].curveOverride &&
          rows[1].nativeControls && rows[1].interpolation == movingSecond && rows[1].values == second,
          "signed camera PMM restores the override beside unchanged timing and registered values");
    for (unsigned i = 0; i < 2; ++i)
        Check(reopened.controls[i].x == edited.controls[i].x && reopened.controls[i].y == edited.controls[i].y &&
              reopened.weights[i] == edited.weights[i], "both signed camera handles retain their exact weights and values");
    nf::EvaluateGlobals(&app, -5.5);
    Check(pose() == editedPose, "PMM restores every sampled camera component including the actual parent");
    nf::EvaluateGlobals(&app, -1.5);
    Check(app.CameraPositionX() == (second[0] + root[0]) * .5 && app.CameraParentModel() == 0 &&
          app.CameraParentBone() == 0, "signed Value leaves the linear bridge to zero and its parent intact");
    std::puts("PASS signed camera Value PMM reload, rotation, native timing, parent and zero bridge");
}

void AuthoredZeroFrameLines(MMDApp& app, plugins::SharedHistory& history) {
    using namespace frame_line_curve_host_checks;
    constexpr GlobalValues rawBefore{2.f, .25f};
    constexpr GlobalValues rawAfter{6.f, .75f};
    constexpr GlobalValues authoredBefore{3.25f, .375f};
    constexpr GlobalValues authoredAfter{7.25f, .875f};
    Check(app.CameraMode() && !negative_frames::Count(&app), "authored-zero fixture has no signed keys");
    RegisterGlobalValues(app, 0, rawBefore);
    RegisterGlobalValues(app, 1, rawAfter);

    std::vector<curve_host::AuthoringEntry> entries;
    for (unsigned family = 0; family < 2; ++family) {
        auto channels = Read(app, family);
        auto& lane = channels[family ? 3 : 0];
        lane.sample = {};
        lane.nativeControls.clear();
        lane.controlGeometry.clear();
        for (auto& key : lane.track.keys) {
            key.tangent = animation_curve::Tangent::Free;
            key.interpolation = animation_curve::Interpolation::Bezier;
            key.inSlope = -.03125;
            key.outSlope = .0625;
            key.inWeight = .25;
            key.outWeight = .375;
            if (key.frame == 0) key.value = authoredBefore[family];
            if (key.frame == 1) key.value = authoredAfter[family];
        }
        entries.push_back({Kind(family), 0, std::move(channels), {}});
    }
    // Install the free curves separately from native pools, using the same
    // rebasing mechanism as a frame-rate conversion before its atomic swap.
    curve_host::AuthoringTable authored;
    std::wstring error;
    Check(curve_host::RebuildAuthoring(app, entries, authored, error), "prepare free tracks independently of the native root rows");
    curve_host::SwapAuthoring(app, authored);
    Check(history.Reset() == MMS_OK, "clear setup records for authored zero frame-line replay");
    history.Collect();

    const auto curves = [&] { return std::array<Bytes, 2>{Encode(Read(app, 0)), Encode(Read(app, 1))}; };
    const auto before = curves();
    SeekTimeline(app, -2);
    Check(ReadGlobalRoots(app) == rawBefore && ReadGlobalPose(app) == authoredBefore && !negative_frames::Count(&app),
        "with no signed keys, negative seek uses the authored zero pose instead of the raw roots");
    SeekTimeline(app, 0);
    Command(app, 256);
    Command(app, 258);
    const auto after = curves();
    Check(history.UndoCount() == 2 && before[0] != after[0] && before[1] != after[1] && ReadGlobalRoots(app) == rawAfter,
        "the two delete commands merge native roots and retime both free curves");
    SeekTimeline(app, -2);
    Check(ReadGlobalPose(app) == authoredAfter, "negative seek uses the newly authored zero pose");
    Command(app, 400);
    const auto lightUndo = ReadGlobalPose(app);
    const bool lightRestored = app.CurrentFrame() == -2 && history.UndoCount() == 1 &&
        lightUndo == GlobalValues{authoredAfter[0], authoredBefore[1]};
    if (!lightRestored) {
        const auto raw = ReadGlobalRoots(app);
        std::printf("authored light Undo at %d: history %zu/%zu, live (%g, %g), native (%g, %g)\n", app.CurrentFrame(),
            history.UndoCount(), history.RedoCount(), lightUndo[0], lightUndo[1], raw[0], raw[1]);
    }
    Check(lightRestored, "Undo restores the effective light pose at the negative playback head");
    Command(app, 400);
    Check(app.CurrentFrame() == -2 && history.RedoCount() == 2 && curves() == before &&
        ReadGlobalRoots(app) == rawBefore && ReadGlobalPose(app) == authoredBefore, "Undo exactly restores the original free curves and effective zero pose");
    Command(app, 401);
    Command(app, 401);
    Check(app.CurrentFrame() == -2 && history.UndoCount() == 2 && curves() == after &&
        ReadGlobalRoots(app) == rawAfter && ReadGlobalPose(app) == authoredAfter && !negative_frames::Count(&app),
        "Redo restores the authored zero pose and the complete retimed free curves without creating signed keys");
    Reopen(app, history, L"ordinary-global-frame-lines-authored-zero.pmm");
    SeekTimeline(app, -2);
    Check(curves() == after && ReadGlobalRoots(app) == rawAfter && ReadGlobalPose(app) == authoredAfter,
        "PMM reopens the exact free layers and still evaluates the effective zeros at a negative playback head");
    curve_host::Reset(&app);
    std::puts("PASS ordinary camera and light frame-line replay with authored zero poses and no negative keys");
}

void NegativeGlobalFrameLines(MMDApp& app, plugins::SharedHistory& history) {
    namespace nf = negative_frames;
    using Values = GlobalValues;
    constexpr Values negative{-2.f, .125f};
    constexpr Values rootBefore{2.f, .25f};
    constexpr Values rootAfter{6.f, .75f};
    constexpr Values draft{-37.5f, .875f};

    const auto seek = [&](int frame) { SeekTimeline(app, frame); };
    const auto pose = [&] { return ReadGlobalPose(app); };
    const auto roots = [&] { return ReadGlobalRoots(app); };
    const auto signedKeys = [&] {
        pmm_extension::Document document;
        nf::Capture(app, document);
        const auto* keys = pmm_extension::Find(document, nf::kPmmKey);
        Check(keys && nf::Count(&app) == 2, "both isolated signed camera and light keys are stored");
        return keys->value;
    };
    const auto journal = [&](std::size_t undo, std::size_t redo) {
        return app.CurrentFrame() == -2 && history.UndoCount() == undo && history.RedoCount() == redo;
    };
    const auto positiveKeys = [&](unsigned cameraFrame, unsigned lightFrame) {
        const auto* camera = FindKey(app.CameraKeys(), 0, cameraFrame);
        const auto* light = FindKey(app.LightKeys(), 0, lightFrame);
        return camera && camera->eye[0] == rootAfter[0] && light && light->color[0] == rootAfter[1];
    };

    Check(app.CameraMode(), "reopened project is still in the real camera/light timeline");
    RegisterGlobalValues(app, 0, rootBefore);
    RegisterGlobalValues(app, 1, rootAfter);
    RegisterGlobalValues(app, -4, negative);
    Check(history.Reset() == MMS_OK, "signed frame-line fixture starts with a fresh common journal");
    history.Collect();
    const auto signedBefore = signedKeys();
    seek(-4);
    Check(pose() == negative, "exact negative keys evaluate to the authored samples");
    seek(-2);
    const auto before = pose();
    Check(roots() == rootBefore && positiveKeys(1, 1) && before[0] > negative[0] && before[0] < rootBefore[0] &&
        before[1] > negative[1] && before[1] < rootBefore[1], "negative interval starts from the original zero-frame baseline");

    seek(1);
    Command(app, 255);
    Command(app, 257);
    seek(-2);
    Check(journal(2, 0) && positiveKeys(2, 2) && pose() == before, "both inserts retime positive keys without changing the signed sample");
    Command(app, 400);
    Check(journal(1, 1) && positiveKeys(2, 1) && pose() == before, "negative-playhead Undo restores the light insert");
    Command(app, 400);
    Check(journal(0, 2) && positiveKeys(1, 1) && pose() == before, "negative-playhead Undo restores the camera insert");
    Command(app, 401);
    Check(journal(1, 1) && positiveKeys(2, 1) && pose() == before, "negative-playhead Redo reapplies the camera insert");
    Command(app, 401);
    Check(journal(2, 0) && positiveKeys(2, 2) && pose() == before, "negative-playhead Redo reapplies the light insert");
    Command(app, 400);
    Command(app, 400);
    Check(journal(0, 2) && positiveKeys(1, 1), "restore the frame-one sources before merging them into zero");

    seek(0);
    Command(app, 256);
    Command(app, 258);
    seek(-2);
    const auto after = pose();
    Check(journal(2, 0) && roots() == rootAfter && after[0] > before[0] && after[1] > before[1] &&
        signedKeys() == signedBefore, "deleting the zero lines merges frame-one keys and changes only the negative interval baseline");
    Command(app, 400);
    Check(journal(1, 1) && roots() == Values{rootAfter[0], rootBefore[1]} && pose() == Values{after[0], before[1]},
        "negative-playhead Undo resamples the clean light against its restored zero key");
    Command(app, 400);
    Check(journal(0, 2) && roots() == rootBefore && positiveKeys(1, 1) && pose() == before,
        "negative-playhead Undo resamples the clean camera against its restored zero key");
    Command(app, 401);
    Check(journal(1, 1) && roots() == Values{rootAfter[0], rootBefore[1]} && pose() == Values{after[0], before[1]},
        "negative-playhead Redo refreshes the camera against its merged zero key");
    Command(app, 401);
    Check(journal(2, 0) && roots() == rootAfter && pose() == after, "negative-playhead Redo refreshes the light against its merged zero key");

    app.CameraPositionX() = draft[0];
    app.LightColor()[0] = draft[1];
    Command(app, 400);
    Check(journal(1, 1) && pose() == draft, "negative-playhead Undo preserves unregistered camera and lighting values");
    Command(app, 400);
    Check(journal(0, 2) && roots() == rootBefore && pose() == draft, "Undo keeps the draft while restoring both root keys");
    Command(app, 401);
    Command(app, 401);
    Check(journal(2, 0) && roots() == rootAfter && pose() == draft && signedKeys() == signedBefore,
        "Redo preserves both live drafts and the authored negative keys");

    seek(-4);
    Check(pose() == negative, "exact negative keys are unchanged after zero-frame Undo and Redo");
    seek(-2);
    Check(pose() == after, "a fresh seek evaluates the registered negative interval again");
    Reopen(app, history, L"ordinary-global-frame-lines-negative-playhead.pmm");
    Check(roots() == rootAfter && signedKeys() == signedBefore, "PMM round trip preserves the merged zero roots and negative key records");
    seek(-2);
    Check(pose() == after, "reopened PMM evaluates the same negative interval");
    std::puts("PASS ordinary camera and light frame-line Undo and Redo at a negative playback head");
}

void NegativeModelFrameLines(MMDApp& app, plugins::SharedHistory& history, unsigned morph) {
    namespace nf = negative_frames;
    constexpr unsigned bone = 0;
    struct BonePose {
        float x;
        std::array<float, 4> rotation;
        bone_scale::Matrix scale;
    };
    struct Pose {
        BonePose bone;
        float weight;
    };
    const auto bonePose = [](float x, float z, float w, float scale) {
        BonePose result{x, {0.f, 0.f, z, w}, {}};
        result.scale.v[0] = scale;
        return result;
    };
    const Pose negative{bonePose(-2.f, -.6f, .8f, 1.125f), .125f};
    const Pose rootBefore{bonePose(2.f, 0.f, 1.f, 1.5f), .375f};
    const Pose rootAfter{bonePose(6.f, .6f, .8f, 2.25f), .75f};
    const Pose draft{bonePose(17.25f, .8f, .6f, 3.5f), .875f};
    const auto close = [](float a, float b) { return std::abs(a - b) < .00002f; };
    const auto sameBone = [&](const BonePose& a, const BonePose& b) {
        return close(a.x, b.x) && std::equal(a.rotation.begin(), a.rotation.end(), b.rotation.begin(), close) &&
            std::equal(a.scale.v.begin(), a.scale.v.end(), b.scale.v.begin(), close);
    };
    const auto samePose = [&](const Pose& a, const Pose& b) { return sameBone(a.bone, b.bone) && close(a.weight, b.weight); };
    const auto model = [&]() -> mdl::ModelRecord& { return *mdl::Mdl(app.ModelSlot(0)); };
    const auto setBone = [&](const BonePose& value) {
        auto& record = model().boneTable[bone];
        record.trans[0] = value.x;
        std::copy(value.rotation.begin(), value.rotation.end(), record.rotQuat);
        model().bonePhysicsState[bone] = 1;
        Check(bone_scale::SetPose(app.ModelSlot(0), bone, value.scale), "author the real model bone scale");
    };
    const auto registerPose = [&](int frame, const Pose& value) {
        SeekTimeline(app, frame);
        auto& record = model();
        std::fill_n(record.boneSelection, record.boneCount, 0);
        record.boneSelection[bone] = 1;
        record.selectedBone = bone;
        setBone(value.bone);
        Command(app, 500);
        record.selectedMorphs[0] = int(morph);
        record.morphs[morph].value = value.weight;
        Command(app, 525);
    };
    const auto pose = [&] {
        const auto& b = model().boneTable[bone];
        return Pose{{b.trans[0], {b.rotQuat[0], b.rotQuat[1], b.rotQuat[2], b.rotQuat[3]},
            bone_scale::Pose(app.ModelSlot(0), bone)}, model().morphs[morph].value};
    };
    const auto key = [&](unsigned boneFrame, unsigned morphFrame) {
        const auto& record = model();
        const auto* b = boneFrame ? FindKey(record.boneKeys, bone, boneFrame) : record.boneKeys + bone;
        const auto* m = morphFrame ? FindKey(record.morphKeys, morph, morphFrame) : record.morphKeys + morph;
        Check(b && m, "native frame-line pool contains both expected bones and expressions");
        return Pose{{b->position[0], {b->rotation[0], b->rotation[1], b->rotation[2], b->rotation[3]},
            bone_scale::Key(app.ModelSlot(0), int(b - record.boneKeys))}, m->value};
    };
    const auto signedKeys = [&] {
        pmm_extension::Document document;
        nf::Capture(app, document);
        const auto* keys = pmm_extension::Find(document, nf::kPmmKey);
        Check(keys && nf::Count(&app) == 2, "both signed model bone and expression key records exist");
        return keys->value;
    };
    const auto journal = [&](std::size_t undo, std::size_t redo) {
        return app.CurrentFrame() == -2 && history.UndoCount() == undo && history.RedoCount() == redo;
    };

    Check(!app.CameraMode() && app.SelectedModel() == app.ModelSlot(0), "reopened project has its real model timeline active");
    const auto checkReplay = [&](bool ok, const char* label) {
        if (!ok) {
            const auto live = pose();
            const auto zero = key(0, 0);
            std::printf("model replay at %d, history %zu/%zu, live (x=%g rz=%g sx=%g weight=%g), zero (x=%g rz=%g sx=%g weight=%g)\n",
                app.CurrentFrame(), history.UndoCount(), history.RedoCount(), live.bone.x, live.bone.rotation[2],
                live.bone.scale.v[0], live.weight, zero.bone.x, zero.bone.rotation[2], zero.bone.scale.v[0], zero.weight);
        }
        Check(ok, label);
    };
    registerPose(0, rootBefore);
    registerPose(1, rootAfter);
    registerPose(-4, negative);
    Check(history.Reset() == MMS_OK, "clear model registration records before replay test");
    history.Collect();
    const auto signedBefore = signedKeys();
    SeekTimeline(app, -4);
    Check(samePose(pose(), negative), "real seek evaluates the exact negative bone and expression keys");
    SeekTimeline(app, -2);
    const auto before = pose();
    Check(samePose(key(0, 0), rootBefore) && samePose(key(1, 1), rootAfter) &&
        !sameBone(before.bone, negative.bone) && !sameBone(before.bone, rootBefore.bone) &&
        before.weight > negative.weight && before.weight < rootBefore.weight,
        "the negative model interval samples the original zero roots");

    SeekTimeline(app, 1);
    Command(app, 255);
    Command(app, 257);
    SeekTimeline(app, -2);
    Check(journal(2, 0) && samePose(key(2, 2), rootAfter) && samePose(pose(), before),
        "model inserts shift positive keys and leave the negative interval untouched");
    Command(app, 400);
    checkReplay(journal(1, 1) && samePose(key(2, 1), rootAfter) && samePose(pose(), before), "negative-playhead Undo restores the expression insert");
    Command(app, 400);
    checkReplay(journal(0, 2) && samePose(key(1, 1), rootAfter) && samePose(pose(), before), "negative-playhead Undo restores the bone insert");
    Command(app, 401);
    Check(journal(1, 1) && samePose(key(2, 1), rootAfter) && samePose(pose(), before), "negative-playhead Redo reapplies the bone insert");
    Command(app, 401);
    Check(journal(2, 0) && samePose(key(2, 2), rootAfter) && samePose(pose(), before), "negative-playhead Redo reapplies the expression insert");
    Command(app, 400);
    Command(app, 400);
    Check(journal(0, 2) && samePose(key(1, 1), rootAfter), "restore the native model frame-one keys before delete zero");

    SeekTimeline(app, 0);
    Command(app, 256);
    Command(app, 258);
    SeekTimeline(app, -2);
    const auto after = pose();
    Check(journal(2, 0) && samePose(key(0, 0), rootAfter) && after.bone.x > before.bone.x &&
        after.bone.rotation[2] > before.bone.rotation[2] && after.bone.scale.v[0] > before.bone.scale.v[0] &&
        after.weight > before.weight && signedKeys() == signedBefore,
        "deleting zero merges native position, rotation, scale and expression, then changes their negative samples");
    Command(app, 400);
    checkReplay(journal(1, 1) && samePose(pose(), {after.bone, before.weight}), "negative-playhead expression Undo resamples the clean expression");
    Command(app, 400);
    checkReplay(journal(0, 2) && samePose(key(0, 0), rootBefore) && samePose(key(1, 1), rootAfter) && samePose(pose(), before),
        "negative-playhead bone Undo resamples clean position, rotation and scale");
    Command(app, 401);
    Check(journal(1, 1) && samePose(pose(), {after.bone, before.weight}), "negative-playhead bone Redo resamples the merged bone root");
    Command(app, 401);
    Check(journal(2, 0) && samePose(pose(), after), "negative-playhead expression Redo resamples the merged expression root");

    setBone(draft.bone);
    model().morphs[morph].value = draft.weight;
    Command(app, 400);
    Command(app, 400);
    Check(journal(0, 2) && samePose(pose(), draft) && samePose(key(0, 0), rootBefore),
        "negative-playhead Undo preserves an unregistered bone transform and expression draft");
    Command(app, 401);
    Command(app, 401);
    Check(journal(2, 0) && samePose(pose(), draft) && samePose(key(0, 0), rootAfter) && signedKeys() == signedBefore,
        "negative-playhead Redo preserves unregistered drafts and both signed tracks");
    SeekTimeline(app, -4);
    Check(samePose(pose(), negative), "exact negative model keys remain unchanged after frame-line replay");
    SeekTimeline(app, -2);
    Check(samePose(pose(), after), "a fresh negative seek restores the evaluated model sample");
    Reopen(app, history, L"ordinary-model-frame-lines-negative-playhead.pmm");
    Check(samePose(key(0, 0), rootAfter) && signedKeys() == signedBefore, "PMM reopens the positive root and signed model key records");
    SeekTimeline(app, -2);
    Check(samePose(pose(), after), "PMM reopens the same negative model pose and expression");
    std::puts("PASS ordinary bone and expression frame-line Undo and Redo at a negative playback head");
}

void FrameLines(MMDApp& app, plugins::SharedHistory& history, bool global) {
    ChooseTimeline(app, global);
    constexpr unsigned frame = 43;
    constexpr float boneOrCameraValue = 3.25f;
    constexpr float morphOrLightValue = .375f;
    unsigned morph = 0;
    app.CurrentFrame() = frame;
    if (global) {
        app.CameraPositionX() = boneOrCameraValue;
        Command(app, 452);
        app.LightColor()[0] = morphOrLightValue;
        Command(app, 468);
    } else {
        auto& model = *mdl::Mdl(app.SelectedModel());
        Check(model.morphCount, "ordinary model frame lines have an expression track");
        morph = model.morphCount > 1 ? 1 : 0;
        model.selectedBone = 0;
        std::fill_n(model.boneSelection, model.boneCount, 0);
        model.boneSelection[0] = 1;
        model.boneTable[0].trans[0] = boneOrCameraValue;
        model.bonePhysicsState[0] = 1;
        Command(app, 500);
        model.selectedMorphs[0] = int(morph);
        model.morphs[morph].value = morphOrLightValue;
        if (!morph) model.physicsMode = 2;
        Command(app, 525);
    }
    Check(history.Reset() == MMS_OK, "clear fixture registration while keeping seeded timeline keys");
    history.Collect();

    const auto has = [&](bool facialOrLight, unsigned at) {
        if (global) {
            if (facialOrLight) {
                const auto* key = FindKey(app.LightKeys(), 0, at);
                return key && key->color[0] == morphOrLightValue;
            }
            const auto* key = FindKey(app.CameraKeys(), 0, at);
            return key && key->eye[0] == boneOrCameraValue;
        }
        const auto* model = mdl::Mdl(app.ModelSlot(0));
        if (!model) return false;
        if (facialOrLight) {
            const auto* key = FindKey(model->morphKeys, morph, at);
            return key && key->value == morphOrLightValue;
        }
        const auto* key = FindKey(model->boneKeys, 0, at);
        return key && key->position[0] == boneOrCameraValue;
    };
    const auto checkFrames = [&](unsigned first, unsigned second, unsigned undo, unsigned redo, const char* label) {
        const bool valid = has(false, first) && has(true, second) && !has(false, first == frame ? frame + 1 : frame) &&
            !has(true, second == frame ? frame + 1 : frame) && history.UndoCount() == undo &&
            history.RedoCount() == redo;
        if (!valid)
            std::printf("frame lines: playhead %d, bone/camera 43=%d 44=%d, morph/light 43=%d 44=%d, journal %zu/%zu, bytes %llu\n",
                app.CurrentFrame(), has(false, frame), has(false, frame + 1), has(true, frame), has(true, frame + 1),
                std::size_t(history.UndoCount()), std::size_t(history.RedoCount()),
                static_cast<unsigned long long>(history.RetainedBytes()));
        Check(valid, label);
    };
    checkFrames(frame, frame, 0, 0, "register both ordinary frame-line sources with their authored payloads");
    if (!global) {
        auto& selectedModel = *mdl::Mdl(app.SelectedModel());
        const auto mark = [&](bool facial, unsigned at) {
            if (facial) FindKey(selectedModel.morphKeys, morph, at)->allocated = 1;
            else FindKey(selectedModel.boneKeys, 0, at)->allocated = 1;
        };
        mark(false, frame);
        mark(true, frame);
    }
    Command(app, 255);
    checkFrames(frame + 1, frame, 1, 0, "ordinary command 255 shifts the bone or camera frame line");
    Command(app, 256);
    checkFrames(frame, frame, 2, 0, "ordinary command 256 pulls the bone or camera frame line back");
    Command(app, 257);
    checkFrames(frame, frame + 1, 3, 0, "ordinary command 257 shifts the expression or light frame line");
    Command(app, 258);
    checkFrames(frame, frame, 4, 0, "ordinary command 258 pulls the expression or light frame line back");
    Command(app, 400);
    checkFrames(frame, frame + 1, 3, 1, "undo command 258");
    Command(app, 400);
    checkFrames(frame, frame, 2, 2, "undo command 257");
    Command(app, 400);
    checkFrames(frame + 1, frame, 1, 3, "undo command 256");
    Command(app, 400);
    checkFrames(frame, frame, 0, 4, "undo command 255");
    Command(app, 401);
    checkFrames(frame + 1, frame, 1, 3, "redo command 255");
    Command(app, 401);
    checkFrames(frame, frame, 2, 2, "redo command 256");
    Command(app, 401);
    checkFrames(frame, frame + 1, 3, 1, "redo command 257");
    Command(app, 401);
    checkFrames(frame, frame, 4, 0, "redo command 258");
    Command(app, 255);
    Command(app, 257);
    checkFrames(frame + 1, frame + 1, 6, 0, "shift both timelines before saving the project");
    if (!global) std::printf("ordinary model frame lines retained %llu bytes for %zu entries\n",
        static_cast<unsigned long long>(history.RetainedBytes()), std::size_t(history.UndoCount()));
    Reopen(app, history, global ? L"ordinary-global-frame-lines.pmm" : L"ordinary-model-frame-lines.pmm");
    checkFrames(frame + 1, frame + 1, 0, 0, "PMM round trip restores both shifted keys and their payloads");
    std::puts(global ? "PASS ordinary camera and light frame-line commands" : "PASS ordinary model bone and expression frame-line commands");
    if (global) {
        AuthoredZeroFrameLines(app, history);
        NegativeGlobalFrameLines(app, history);
    } else NegativeModelFrameLines(app, history, morph);
}
}
