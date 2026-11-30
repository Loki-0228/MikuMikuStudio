// Included in model_motion_bake_checks after Scene and the baked FBX fixture.
namespace fbx_source_test {
namespace ac = animation_curve;
using File = std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)>;

ac::Key Key(int frame, double value, ac::Interpolation interpolation) {
    ac::Key key;
    key.frame = frame;
    key.value = value;
    key.interpolation = interpolation;
    key.tangent = ac::Tangent::Free;
    return key;
}

bone_curve::Tracks SeedCurves(Scene& f) {
    const unsigned char controls[3][4] = {{16,90,100,119}, {50,5,85,95}, {22,22,104,104}};
    const float translations[2][3] = {{4,-3,7}, {-2,4,-1}};
    auto* keys = f.first.m->boneKeys;
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned previous = i == 0 ? 0 : 3, slot = 3 + i;
        keys[slot] = keys[0];
        keys[slot].frame = (i + 1) * 6;
        keys[slot].previous = previous;
        keys[slot].next = 0;
        keys[previous].next = slot;
        for (int axis = 0; axis < 3; ++axis) {
            keys[slot].position[axis] = translations[i][axis];
            for (int point = 0; point < 4; ++point)
                keys[slot].interpolation[point * 4 + axis] = controls[axis][point];
        }
    }
    using I = ac::Interpolation;
    bone_curve::Tracks tracks;
    for (int lane = 0; lane < 9; ++lane) {
        // Distinct middle times catch exporting the union of native mirror keys.
        const int mid = 3 + lane;
        const double first = lane >= 6 ? 1.0 : (lane == 0 ? -1.0 : 0.0);
        const double middle = lane >= 6 ? 1.25 + .08 * lane : 2.0 + 3.0 * lane;
        const double last = lane >= 6 ? .92 : -3.0 - lane;
        auto& k = tracks[lane].keys;
        k = {Key(0, first, I::Linear), Key(mid, middle, I::Bezier), Key(12, last, I::Bezier)};
        const double slope = lane >= 6 ? .04 : 1.3;
        k[0].outWeight = .18;
        k[0].outSlope = slope;
        k[1].inWeight = .43;
        k[1].inSlope = -.5 * slope;
        k[1].outWeight = .47;
        k[1].outSlope = -.8 * slope;
        k[2].inWeight = .21;
        k[2].inSlope = .9 * slope;
    }
    tracks[1].keys[1].interpolation = I::Step;
    tracks[1].keys[2].interpolation = I::Linear;
    tracks[2].keys[1].interpolation = I::Linear;
    std::string error;
    Check(bone_curve::Write(f.first.raw(), 1, tracks, error), "install independently keyed MMS free TRS curves");
    f.app->LastRegisteredFrame() = f.first.m->maxFrame = 12;
    return tracks;
}

const ufbx_anim_curve* Channel(const ufbx_anim_layer* layer, const ufbx_node* node, int lane) {
    const char* properties[] = {"Lcl Translation", "Lcl Rotation", "Lcl Scaling"};
    auto* property = ufbx_find_anim_prop(layer, &node->element, properties[lane / 3]);
    Check(property && property->anim_value && property->anim_value->curves[lane % 3], "find named TRS axis animation");
    return property->anim_value->curves[lane % 3];
}

void CheckTimes(const ufbx_anim_curve* curve, int first, int middle, int last) {
    std::vector<int> expected{first};
    if (first < middle && middle < last) expected.push_back(middle);
    expected.push_back(last);
    Check(curve->keyframes.count == expected.size(), "FBX contains only original channel keys and clip boundaries");
    for (size_t i = 0; i < expected.size(); ++i)
        Check(std::abs(curve->keyframes.data[i].time * 30 - (expected[i] - first)) < 1e-7,
              "preserve sparse source times and move the start of a clip to zero");
}

void CheckNativeRotation(bool multiAxis, int first, int last) {
    Scene f;
    auto* keys = f.first.m->boneKeys;
    const int frames[]{0, 1, 6, 12};
    const int slots[]{0, 3, 4, 5};
    const float positions[]{0, 10, -4, 3};
    const float halfAngles[]{0, .22f, .59f, -.31f};
    const unsigned char timing[4][4] = {{96,10,32,110}, {50,5,50,95}, {20,20,107,107}, {23,87,99,111}};
    for (int k = 0; k < 4; ++k) {
        auto& key = keys[slots[k]];
        key.frame = frames[k];
        key.previous = k ? slots[k - 1] : 0;
        key.next = k < 3 ? slots[k + 1] : 0;
        key.position[0] = key.position[1] = positions[k];
        const float sine = std::sin(halfAngles[k]);
        // A single Y axis has an exact ZXY Euler representation. A diagonal
        // axis is a great-circle rotation requiring multiple Euler components.
        key.rotation[0] = multiAxis ? sine * .6f : 0;
        key.rotation[1] = multiAxis ? sine * .8f : sine;
        key.rotation[2] = 0;
        key.rotation[3] = std::cos(halfAngles[k]);
        for (int lane = 0; lane < 4; ++lane)
            for (int point = 0; point < 4; ++point)
                key.interpolation[point * 4 + lane] = timing[lane][point];
    }
    f.app->LastRegisteredFrame() = f.first.m->maxFrame = 12;
    const auto reference = BoneEvaluationSource::Capture(f.first.raw());
    const auto context = BoneTransformContext::Create();
    const auto path = std::filesystem::current_path() / (L"native-rotation-" + std::to_wstring(GetCurrentProcessId()) +
                                                         L"-" + std::to_wstring(GetTickCount64()) + L".fbx");
    recording_output_path::Selection dest;
    Check(reference && context && recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS &&
          !dest.existing, "prepare native rotation clip and independent pose evaluator");
    bake::Request request;
    request.mode = bake::Mode::FbxSourceCurves;
    request.bones = {0}; request.first = first; request.last = last; request.destination = &dest;
    const auto result = f.Apply(request);
    Check(result.fbxBakedChannels == (multiAxis ? 3 : 0),
          "only multi-component quaternion rotation needs evaluated channels, independent position handles stay direct");
    std::ifstream input(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), {});
    input.close();
    ufbx_error error{};
    File file(ufbx_load_memory(bytes.data(), bytes.size(), nullptr, &error), ufbx_free_scene);
    Check(file && file->anim_stacks.count == 1 && file->anim_stacks.data[0]->layers.count == 1, "parse native rotation FBX");
    const auto* stack = file->anim_stacks.data[0];
    const auto* layer = stack->layers.data[0];
    const auto* node = ufbx_find_node(file.get(), "bone-0");
    Check(node != nullptr, "find joint for native rotation clip");
    const auto* x = Channel(layer, node, 0);
    const auto* y = Channel(layer, node, 1);
    const auto* ry = Channel(layer, node, 4);
    if (multiAxis) {
        Check(ry->keyframes.count == size_t(last - first + 1), "multi-axis source rotation is baked at every frame");
    } else {
        std::vector<int> kept{first};
        for (int frame : frames) if (frame > first && frame < last) kept.push_back(frame);
        kept.push_back(last);
        Check(ry->keyframes.count == kept.size(), "single-axis rotation retains exactly its sparse source keys and boundaries");
        for (size_t i = 0; i < kept.size(); ++i) {
            const auto& key = ry->keyframes.data[i];
            Check(std::abs(key.time * 30 - (kept[i] - first)) < 1e-7, "absolute source rotation key time rebased to clip");
            if (i + 1 < kept.size()) Check(key.interpolation == UFBX_INTERPOLATION_CUBIC, "source SLERP retains non-linear timing");
        }
    }
    for (int quarter = first * 4; quarter <= last * 4; ++quarter) {
        const double frame = quarter / 4.0, time = (frame - first) / 30.0;
        const auto sourceFrame = reference->Evaluate(frame, *context);
        BoneEvaluationPose expected{};
        Check(sourceFrame && sourceFrame->BoneAt(0, expected), "sample independently evaluated native quaternion and translation");
        const double readX = ufbx_evaluate_curve(x, time, 0);
        const double readY = ufbx_evaluate_curve(y, time, 0);
        Check(std::abs(readX - expected.jointPosition[0]) < .005 && std::abs(readY - expected.jointPosition[1]) < .005,
              "crossed or coincident time handles retain the native subframe trajectory after clipping");
        if (quarter == 1)
            Check(std::abs(readX - .7084) < .005, "crossed handles at frame 0.25 keep the native easing between adjacent frames");
        if (multiAxis && quarter % 4) continue;
        File evaluated(ufbx_evaluate_scene(file.get(), stack->anim, time, nullptr, &error), ufbx_free_scene);
        const auto* joint = evaluated ? ufbx_find_node(evaluated.get(), "bone-0") : nullptr;
        Check(joint != nullptr, "evaluate exported native rotation");
        for (int col = 0; col < 3; ++col) for (int row = 0; row < 3; ++row)
            Check(std::abs(joint->node_to_world.cols[col].v[row] - expected.scaled[col * 4 + row]) < .003,
                  "decoded native quaternion rotation matches MMS across the clip");
    }
    Check(std::filesystem::remove(path), "remove this test's native rotation FBX");
}

void CheckIkSibling() {
    std::array<mdl::BoneRecord, 5> bones{};
    std::array<unsigned char, 5> edited{}, selected{}, active{1,1,1,1,1};
    std::array<unsigned, 5> cursors{0,1,2,3,4};
    Scene f;
    auto& m = *f.first.m;
    m.boneTable = bones.data(); m.boneCount = unsigned(bones.size());
    m.bonePhysicsState = edited.data(); m.boneSelection = selected.data();
    m.boneTrackActive = active.data(); m.boneKeyCursors = cursors.data();
    for (unsigned i = 0; i < bones.size(); ++i) {
        bones[i] = f.records[0];
        std::snprintf(bones[i].name, sizeof bones[i].name, "ik-branch-%u", i);
        m.boneKeys[i] = m.boneKeys[0];
    }
    // The link and its ordinary side branch share a layer. MMS calculates
    // the side branch before CCD and only revisits IK participants afterward.
    bones[1].type = mdl::BoneType::UnderIk; bones[1].parent = 0;
    bones[2].type = mdl::BoneType::Effector; bones[2].parent = 1; bones[2].position[1] = 1;
    bones[3].type = mdl::BoneType::Ik; bones[3].position[1] = 1;
    bones[4].parent = 1; bones[4].position[0] = 1;
    f.chain.boneIndex = 3; f.chain.targetBone = 2;
    f.link = 1; f.chain.linkCount = 1; f.chain.links = &f.link;
    f.chain.iterations = 16; f.chain.maxAngle = .4f;
    m.ikChainCount = 1; m.ikChains = &f.chain;
    m.displayKeys[0].ikStates[0] = 1;
    m.boneKeys[5] = m.boneKeys[3];
    m.boneKeys[5].frame = 4; m.boneKeys[5].previous = 3;
    m.boneKeys[5].position[0] = 1; m.boneKeys[5].position[1] = -1;
    m.boneKeys[3].next = 5; m.searchCursor = 6;
    f.app->LastRegisteredFrame() = m.maxFrame = 4;

    const auto reference = BoneEvaluationSource::Capture(f.first.raw());
    const auto context = BoneTransformContext::Create();
    const auto path = std::filesystem::current_path() / (L"ik-sibling-" + std::to_wstring(GetCurrentProcessId()) +
                                                         L"-" + std::to_wstring(GetTickCount64()) + L".fbx");
    recording_output_path::Selection dest;
    Check(reference && context && recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS &&
          !dest.existing, "prepare ordinary side branch rooted at an animated IK link");
    bake::Request request;
    request.mode = bake::Mode::FbxSourceCurves; request.bones = {4}; request.last = 4; request.destination = &dest;
    f.Apply(request);
    std::ifstream input(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), {});
    input.close();
    ufbx_error error{};
    File file(ufbx_load_memory(bytes.data(), bytes.size(), nullptr, &error), ufbx_free_scene);
    Check(file && file->anim_stacks.count == 1, "decode IK side-branch export");
    double parentMotion = 0, branchError = 0;
    for (int frame = 0; frame <= 4; ++frame) {
        const auto sample = reference->Evaluate(frame, *context);
        BoneEvaluationPose parent{}, side{};
        File evaluated(ufbx_evaluate_scene(file.get(), file->anim_stacks.data[0]->anim, frame / 30.0, nullptr, &error), ufbx_free_scene);
        const auto* node = evaluated ? ufbx_find_node(evaluated.get(), bones[4].name) : nullptr;
        Check(node && sample && sample->BoneAt(1, parent) && sample->BoneAt(4, side), "sample solved link and ordinary sibling world transforms");
        for (int col = 0; col < 4; ++col) for (int row = 0; row < 3; ++row) {
            const double want = col == 3 ? side.jointPosition[row] : side.scaled[col * 4 + row];
            branchError = std::max(branchError, std::abs(node->node_to_world.cols[col].v[row] - want));
            if (col < 3) parentMotion = std::max(parentMotion, std::abs(double(parent.scaled[col * 4 + row]) - (col == row ? 1. : 0.)));
        }
    }
    std::fprintf(stderr, "IK side branch: solved parent motion %.6g, exported sibling world error %.6g\n", parentMotion, branchError);
    Check(parentMotion > .25, "test scene actually rotates the side branch's parent during CCD");
    Check(branchError < .004, "FBX side branch must match MMS when its parent changes after the branch was evaluated");
    Check(std::filesystem::remove(path), "remove this test's IK side branch FBX");
}

void CompareFile(const std::filesystem::path& path, Scene& f, const bone_curve::Tracks& tracks, int first, int last) {
    std::ifstream input(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), {});
    ufbx_error error{};
    File file(ufbx_load_memory(bytes.data(), bytes.size(), nullptr, &error), ufbx_free_scene);
    Check(file && file->anim_stacks.count == 1 && file->anim_stacks.data[0]->layers.count == 1,
          "ufbx opens source-key FBX and its animation layer");
    const auto* stack = file->anim_stacks.data[0];
    const auto* layer = stack->layers.data[0];
    const auto* vmd = ufbx_find_node(file.get(), "bone-0");
    const auto* free = ufbx_find_node(file.get(), "bone-1");
    Check(vmd && free && free->rotation_order == UFBX_ROTATION_ORDER_ZXY, "read source nodes and MMS Euler order");
    for (int axis = 0; axis < 3; ++axis) CheckTimes(Channel(layer, vmd, axis), first, 6, last);
    for (int lane = 0; lane < 9; ++lane) {
        const auto* curve = Channel(layer, free, lane);
        CheckTimes(curve, first, tracks[lane].keys[1].frame, last);
        for (int quarter = first * 4; quarter <= last * 4; ++quarter) {
            const double frame = quarter / 4.0;
            const double actual = ufbx_evaluate_curve(curve, (frame - first) / 30.0, 0);
            const double expected = ac::Evaluate(tracks[lane], frame).value;
            if (std::abs(actual - expected) >= .003)
                std::fprintf(stderr, "FBX free channel %d at %.2f: expected %.8g, decoded %.8g\n", lane, frame, expected, actual);
            Check(std::abs(actual - expected) < .003, "match authored free TRS channels between their keys");
        }
    }
    if (first == 0) {
        const auto* x = Channel(layer, free, 0)->keyframes.data;
        const double span = x[1].time - x[0].time;
        Check(x[0].interpolation == UFBX_INTERPOLATION_CUBIC &&
              std::abs(x[0].right.dx / span - .18) < .0002 && std::abs(x[1].left.dx / span - .43) < .0002 &&
              std::abs(x[0].right.dy / x[0].right.dx / 30 - 1.3) < .0001,
              "decode independent cubic weights and a slope expressed per frame");
        const auto* y = Channel(layer, free, 1)->keyframes.data;
        Check(y[0].interpolation == UFBX_INTERPOLATION_CONSTANT_PREV && y[1].interpolation == UFBX_INTERPOLATION_LINEAR,
              "decode a held segment followed by a linear segment");
    }
    const auto source = BoneEvaluationSource::Capture(f.first.raw());
    const auto math = BoneTransformContext::Create();
    Check(source && math, "capture MMS pose independently of FBX");
    for (int quarter = first * 4; quarter <= last * 4; ++quarter) {
        const double frame = quarter / 4.0;
        const auto reference = source->Evaluate(frame, *math);
        File decoded(ufbx_evaluate_scene(file.get(), stack->anim, (frame - first) / 30.0, nullptr, &error), ufbx_free_scene);
        Check(reference && decoded, "evaluate MMS and FBX between keys");
        for (int bone = 0; bone < 2; ++bone) {
            BoneEvaluationPose expected{};
            const auto* joint = ufbx_find_node(decoded.get(), f.records[bone].name);
            Check(joint && reference->BoneAt(bone, expected), "find the evaluated VMD or free-curve joint");
            for (int col = 0; col < 4; ++col) for (int row = 0; row < 3; ++row) {
                const double want = col == 3 ? expected.jointPosition[row] : expected.scaled[col * 4 + row];
                const double actual = joint->node_to_world.cols[col].v[row];
                // MMS uses twelve bisections for native VMD easing. The parsed
                // FBX uses floating-point handles and a continuous cubic solve.
                if (std::abs(actual - want) >= .004)
                    std::fprintf(stderr, "FBX source joint %d at %.2f [%d,%d]: expected %.8g, decoded %.8g\n",
                                 bone, frame, col, row, want, actual);
                Check(std::abs(actual - want) < .004, "decoded fractional world pose agrees with the MMS evaluator");
            }
        }
    }
}

void CheckBoneMorphClip(float directPeak, float groupPeak) {
    std::array<mdl::MorphRecord, 2> morphs{};
    mdl::PmxBoneMorphEntry boneEntry{0, {0, 8, 0}, {0, 0, .70710677f, .70710677f}};
    mdl::PmxGroupMorphEntry groupEntry{0, .5f};
    Scene f;
    plugins::NativePoseTestBinding bound(*f.app, f.history);
    const auto tracks = SeedCurves(f);
    auto& model = *f.first.m;
    model.morphs = morphs.data();
    model.morphCount = static_cast<unsigned>(morphs.size());
    std::strcpy(morphs[0].name, "bone-morph");
    morphs[0].type = 2;
    morphs[0].boneCount = 1;
    morphs[0].boneEntries = &boneEntry;
    std::strcpy(morphs[1].name, "group");
    morphs[1].type = 0;
    morphs[1].groupCount = 1;
    morphs[1].groupEntries = &groupEntry;
    for (unsigned i = 0; i < morphs.size(); ++i) {
        morphs[i].panel = mdl::MorphPanel::other;
        morphs[i].value = .75f; // Unsaved slider pose, independent of the clip.
        const float peak = i == 0 ? directPeak : groupPeak;
        auto* keys = model.morphKeys;
        keys[i] = {0, 0, i + 2, 0, 1};
        keys[i + 2] = {6, i, i + 4, peak, 1};
        keys[i + 4] = {12, i + 2, i + 6, 0, 1};
        keys[i + 6] = {18, i + 4, 0, 1, 1}; // Active after the requested range.
    }
    f.app->LastRegisteredFrame() = model.maxFrame = 18;
    const auto source = BoneEvaluationSource::Capture(f.first.raw());
    const auto math = BoneTransformContext::Create();
    const auto path = std::filesystem::current_path() / (L"bone-morph-clip-" + std::to_wstring(GetCurrentProcessId()) +
                                                         L"-" + std::to_wstring(GetTickCount64()) + L".fbx");
    recording_output_path::Selection dest;
    Check(source && math && recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS && !dest.existing,
          "prepare PMX bone and group morph source export");
    bake::Request request;
    request.mode = bake::Mode::FbxSourceCurves;
    request.last = 12;
    request.bones = {0, 1};
    request.destination = &dest;
    const auto result = f.Apply(request);
    const float effectivePeak = directPeak + .5f * groupPeak;
    Check(result.fbxBakedChannels == (effectivePeak ? 9 : 0),
          "only an effective bone morph inside the export interval requires baking its target");
    std::ifstream input(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), {});
    input.close();
    ufbx_error error{};
    File file(ufbx_load_memory(bytes.data(), bytes.size(), nullptr, &error), ufbx_free_scene);
    Check(file && file->anim_stacks.count == 1 && file->anim_stacks.data[0]->layers.count == 1, "decode bone morph clip");
    const auto* stack = file->anim_stacks.data[0];
    const auto* layer = stack->layers.data[0];
    const auto* target = ufbx_find_node(file.get(), "bone-0");
    const auto* sibling = ufbx_find_node(file.get(), "bone-1");
    Check(target && sibling, "find the morph target and its unrelated FK sibling");
    for (int lane = 0; lane < 9; ++lane)
        CheckTimes(Channel(layer, sibling, lane), 0, tracks[lane].keys[1].frame, 12);
    if (effectivePeak == 0)
        for (int axis = 0; axis < 3; ++axis) CheckTimes(Channel(layer, target, axis), 0, 6, 12);
    for (int frame = 0; frame <= request.last; ++frame) {
        const auto reference = source->Evaluate(frame, *math);
        BoneEvaluationPose pose{};
        File decoded(ufbx_evaluate_scene(file.get(), stack->anim, frame / 30.0, nullptr, &error), ufbx_free_scene);
        const auto* joint = decoded ? ufbx_find_node(decoded.get(), "bone-0") : nullptr;
        Check(joint && reference && reference->BoneAt(0, pose), "evaluate exported and MMS bone morph poses");
        if (frame == 6)
            Check(std::abs(pose.jointPosition[1] - (-3.0 + 8 * effectivePeak)) < .001,
                  "the keyed FK translation and direct or group-derived morph offset both reach the reference pose");
        for (int col = 0; col < 4; ++col) for (int row = 0; row < 3; ++row) {
            const double expected = col == 3 ? pose.jointPosition[row] : pose.scaled[col * 4 + row];
            Check(std::abs(joint->node_to_world.cols[col].v[row] - expected) < .004,
                  "preserve evaluated FK translation and morph rotation without a source curve overwriting them");
        }
    }
    Check(std::filesystem::remove(path), "remove this test's bone morph FBX");
}
}

void FbxSourceKeyframes() {
    fbx_source_test::CheckIkSibling();
    for (const bool multiAxis : {false, true}) {
        fbx_source_test::CheckNativeRotation(multiAxis, 0, 12);
        fbx_source_test::CheckNativeRotation(multiAxis, 2, 10);
    }
    fbx_source_test::CheckBoneMorphClip(0, 0);
    fbx_source_test::CheckBoneMorphClip(1, 0);
    fbx_source_test::CheckBoneMorphClip(0, 1);
    Scene f;
    plugins::NativePoseTestBinding bound(*f.app, f.history);
    const auto tracks = fbx_source_test::SeedCurves(f);
    f.Commit(panel::kReadoutPosXEdit, "5");
    f.Commit(panel::kReadoutPosYEdit, "8");
    Check(f.history.History(false) == MMS_OK && f.history.UndoCount() == 1 && f.history.RedoCount() == 1,
          "seed real editor history on both sides of the current pose");
    const auto original = RegistrationKeys(f.first);
    const auto authored = bone_curve::AuthoringState::Capture(f.first.raw());
    const auto intact = [&] {
        Check(f.app->CurrentFrame() == 3 && f.app->SceneModified() &&
              f.records[0].trans[0] == 5 && f.records[0].trans[1] == 0 &&
              f.history.UndoCount() == 1 && f.history.RedoCount() == 1 && SameRegistrationKeys(f.first, original) &&
              authored->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())),
              "source export preserves timeline, staged edits, native and free keys and history");
    };
    for (int first : {0, 2}) {
        const auto path = std::filesystem::current_path() /
            (L"source-curves-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".fbx");
        recording_output_path::Selection dest;
        Check(recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS && !dest.existing, "fresh source-curve FBX path");
        bake::Request request;
        request.mode = bake::Mode::FbxSourceCurves;
        request.first = first;
        request.last = first == 0 ? 12 : 10;
        request.bones = {0, 1};
        request.destination = &dest;
        const auto cancelled = bake::Run(*f.app, request, [](int,int) { return false; });
        Check(cancelled.cancelled && !cancelled.success && !std::filesystem::exists(path), "cancel direct export before publication");
        intact();
        const auto exported = f.Apply(request);
        Check(!exported.fbxBakedChannels, "both independent root bones export all source channels directly");
        fbx_source_test::CompareFile(path, f, tracks, request.first, request.last);
        intact();
        Check(std::filesystem::remove(path), "remove this test's source-key FBX");
    }
    Check(f.history.History(true) == MMS_OK && f.records[0].trans[1] == 8 &&
          f.history.History(false) == MMS_OK && f.records[0].trans[1] == 0,
          "pre-existing redo and undo still apply to the staged edit after both exports");
}

void FbxExternalParent() {
    Scene provider;
    Scene consumer;
    consumer.app->ModelSlot(1) = provider.first.raw();
    provider.first.m->comboSelIndex2 = 1;
    consumer.first.m->comboSelIndex2 = 2;
    consumer.first.m->displayKeys[0].selectorStates[0] = {1, 0};
    auto* keys = provider.first.m->boneKeys;
    keys[3] = keys[0];
    keys[3].frame = 4;
    keys[3].position[0] = 6;
    keys[0].next = 3;
    const BoneSceneModelInput inputs[] = {
        {0, {1, 0, 1}, consumer.first.raw()}, {1, {2, 0, 1}, provider.first.raw()}
    };
    const auto source = BoneSceneSource::Capture(inputs, 2);
    const auto math = BoneTransformContext::Create();
    const auto path = std::filesystem::current_path() / (L"external-parent-" + std::to_wstring(GetCurrentProcessId()) +
                                                         L"-" + std::to_wstring(GetTickCount64()) + L".fbx");
    recording_output_path::Selection dest;
    Check(source && math && recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS && !dest.existing,
          "prepare consumer and animated external parent for isolated export");
    bake::Request request;
    request.mode = bake::Mode::FbxSourceCurves;
    request.last = 4;
    request.bones = {0};
    request.destination = &dest;
    const auto result = consumer.Apply(request);
    Check(result.fbxBakedChannels == 9, "a whole-model external parent drives the exported root");
    std::ifstream input(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), {});
    input.close();
    ufbx_error error{};
    fbx_source_test::File file(ufbx_load_memory(bytes.data(), bytes.size(), nullptr, &error), ufbx_free_scene);
    Check(file && file->anim_stacks.count == 1, "decode FBX for the externally parented root");
    double firstPosition = 0;
    for (int frame = 0; frame <= request.last; ++frame) {
        const auto reference = source->Evaluate(frame, *math);
        BoneEvaluationPose expected{};
        fbx_source_test::File decoded(ufbx_evaluate_scene(file.get(), file->anim_stacks.data[0]->anim, frame / 30.0,
                                                         nullptr, &error), ufbx_free_scene);
        Check(reference && reference->ModelFrame(0) && reference->ModelFrame(0)->BoneAt(0, expected) && decoded,
              "sample consumer and target together at the exported frame");
        const auto* root = ufbx_find_node(decoded.get(), consumer.records[0].name);
        Check(root && std::abs(root->node_to_world.cols[3].x - expected.jointPosition[0]) < 1e-5,
              "export the consumer root's scene-space movement inherited from a second model");
        if (frame == 0) firstPosition = expected.jointPosition[0];
        if (frame == request.last)
            Check(std::abs(expected.jointPosition[0] - firstPosition) > 1, "external target visibly moves the consumer root");
    }
    Check(std::filesystem::remove(path), "remove this test's external-parent FBX");
}
