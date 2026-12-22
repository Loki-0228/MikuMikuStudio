#include <thread>
namespace {
void CheckStableSceneView() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bone{}; mdl::BoneKey keys[16]{};
    mdl::MorphRecord morph{}; mdl::MorphKey morphKey{};
    mdl::PmxGroupMorphEntry group{0, .25f};
    mdl::DisplayKey display[4]{};
    unsigned char enabled = 1, selection = 1;
    mdl::BoneReference parent{-1, -1};
    mdl::BoneOrderEntry order{};
    mdl::IkChain chain{}; std::uint16_t link = 0;
    mdl::PmxIkLinkRecord boneLink{};
    auto text = Text(L"鍏变韩鍚嶇О");
    model->boneCount = 1; model->boneTable = &bone; model->boneKeys = keys;
    model->boneSelection = &selection; model->ikChainCount = 1; model->ikChains = &chain;
    chain.linkCount = 1; chain.links = &link;
    bone.ikLinkCount = 1; bone.ikLinks = &boneLink; bone.jpText = text.get();
    model->pmxTextBuffers[0] = text.get();
    model->morphCount = 1; model->morphs = &morph; model->morphKeys = &morphKey;
    morph.groupCount = 1; morph.groupEntries = &group;
    model->displayKeys = display; display[0].ikStates = &enabled; display[0].selectorStates = &parent;
    model->boneOrderCount = 1; model->boneOrderTable = &order;
    state->modelSlots[7] = model.get(); state->currentFrame = 10;
    mdl::AccessoryRecord accessory{}; D3DMATERIAL9 material{};
    char paths[1][2048]{}; unsigned char textureType = 4;
    material.Diffuse.r = .8f; accessory.materialCount = 1; accessory.materials = &material;
    accessory.texturePaths = paths; accessory.textureTypes = &textureType;
    state->objectSlots[254] = &accessory; state->axisMeshObject = &accessory;
    plugins::LegacyMemoryCapacities caps; caps.models[7] = {8, 1, 4};
    plugins::LegacySceneMemoryView view;
    auto snapshot = [&](uint64_t generation, uint64_t revision, bool geometry = true) {
        return std::make_unique<plugins::LegacySceneMemory>(*state, legacy_test::ModelMarks{*state, revision}.Bind(caps),
                                                          generation, revision, geometry);
    };
    Check(view.Root() == nullptr && !view.HasChanges(), "empty native view");
    view.Refresh(snapshot(1, 1));
    auto* root = static_cast<mmp::MMDMainData*>(view.Root());
    auto* publishedModel = root->model_data[7];
    auto* bones = publishedModel->bone_current_data;
    auto* pool = &publishedModel->bone_keyframe_pool[0];
    auto* displayPool = &publishedModel->configuration_keyframe[0];
    auto* publishedAccessory = static_cast<mmp::MMDAccessoryData*>(root->object_list[254]);
    const auto* savedName = bones[0].name_utf16;
    const auto* savedText = publishedModel->pmx_name_jp_utf16;
    const auto* savedMorph = publishedModel->morph_data;
    Check(root->now_frame == 10 && pool[7].frame_no == 0 && displayPool[3].frame_number == 0,
          "declared free key capacity must be readable and zero");
    Check(savedName != text.get() && std::wcscmp(savedName, L"鍏变韩鍚嶇О") == 0 &&
          root->builtin_accessory == publishedAccessory && publishedAccessory->materials != &material,
          "rebased text/material/built-in pointers");
    const auto* nativeModel = reinterpret_cast<const mdl::ModelRecord*>(publishedModel);
    Check(nativeModel->ikChains != &chain && nativeModel->ikChains[0].links != &link &&
          nativeModel->ikChains[0].links[0] == 0 && nativeModel->boneTable[0].ikLinks != &boneLink &&
          nativeModel->morphs[0].groupEntries != &group && nativeModel->morphs[0].groupEntries[0].weight == .25f &&
          nativeModel->displayKeys[0].ikStates != &enabled && nativeModel->displayKeys[0].selectorStates != &parent,
          "all nested record families relocate to retained storage");
    // Include pointer-shaped numeric bytes: relocation must use declarations,
    // not a scan for values that happen to match an allocation address.
    const auto pointerBits = reinterpret_cast<uint64_t>(keys);
    std::memcpy(bone.matInit, &pointerBits, sizeof(pointerBits));
    bone.trans[0] = 3.5f; state->currentFrame = 30;
    keys[0].next = 7; keys[7].frame = 30; keys[7].position[2] = 6.25f;
    display[0].next = 3; display[3].frame = 30;
    material.Diffuse.r = .6f; group.weight = .75f;
    view.Refresh(snapshot(1, 2));
    Check(view.Root() == root && root->model_data[7] == publishedModel &&
          publishedModel->bone_current_data == bones && &publishedModel->bone_keyframe_pool[0] == pool &&
          &publishedModel->configuration_keyframe[0] == displayPool &&
          bones[0].name_utf16 == savedName && publishedModel->pmx_name_jp_utf16 == savedText &&
          publishedModel->morph_data == savedMorph && root->object_list[254] == publishedAccessory,
          "unchanged source allocations moved during refresh");
    uint64_t copiedBits = 0; std::memcpy(&copiedBits, nativeModel->boneTable[0].matInit, sizeof(copiedBits));
    Check(root->now_frame == 30 && bones[0].keyframe_position.x == 3.5f && pool[7].frame_no == 30 &&
          pool[7].position[2] == 6.25f && copiedBits == pointerBits && publishedAccessory->materials[0].Diffuse.r == .6f &&
          nativeModel->morphs[0].groupEntries[0].weight == .75f && !view.HasChanges(), "retained view refresh values");
    auto expectRejected = [&](std::unique_ptr<plugins::LegacySceneMemory> candidate, const char* message) {
        bool rejected = false;
        try { view.Refresh(std::move(candidate)); } catch (const std::runtime_error&) { rejected = true; }
        Check(rejected && view.Root() == root && root->now_frame == 30 && root->model_data[7] == publishedModel,
              message);
    };
    const auto pristine = view.CaptureEdits();
    Check(pristine.Blocks().empty() && view.IsCurrent(pristine), "clean edit capture");
    root->now_frame = 31;
    bones[0].keyframe_position.x = 7.5f;
    pool[6].frame_no = 99;
    publishedAccessory->materials[0].Diffuse.r = .3f;
    // Include both a previously non-null pointer and a null pointer, plus a
    // pointer in a free pool slot. Capture must never follow any of them.
    publishedModel->bone_current_data = reinterpret_cast<mmp::BoneCurrentData*>(UINT_PTR{1});
    auto* nativeAccessory = reinterpret_cast<mdl::AccessoryRecord*>(publishedAccessory);
    nativeAccessory->mesh = reinterpret_cast<decltype(nativeAccessory->mesh)>(UINT_PTR{3});
    auto* nativeDisplay = reinterpret_cast<mdl::DisplayKey*>(displayPool);
    nativeDisplay[2].ikStates = reinterpret_cast<unsigned char*>(UINT_PTR{5});
    const auto edits = view.CaptureEdits();
    bool captureBudget = false;
    try { (void)view.CaptureEdits(1); } catch (const std::runtime_error&) { captureBudget = true; }
    Check(captureBudget && view.IsCurrent(edits), "failed edit capture changed the view");
    Check(!view.IsCurrent(pristine) && view.IsCurrent(edits) && edits.Blocks().size() == 7 &&
          edits.SceneGeneration() == 1 && edits.SceneRevision() == 2,
          "mixed scalar, key, material and pointer capture");
    size_t pointers = 0;
    bool boneCaptured = false, poolCaptured = false, displayCaptured = false;
    for (const auto& block : edits.Blocks()) {
        pointers += block.changedPointers.size();
        Check(block.before.size() == block.after.size() && !block.changed.empty(), "owned edit images");
        if (*block.storageType == typeid(mdl::BoneRecord)) {
            float before = 0, after = 0;
            std::memcpy(&before, block.before.data() + offsetof(mdl::BoneRecord, trans), sizeof(before));
            std::memcpy(&after, block.after.data() + offsetof(mdl::BoneRecord, trans), sizeof(after));
            unsigned owner = UINT_MAX;
            MmsObjectRef object{};
            boneCaptured = block.sourceIdentity != reinterpret_cast<uintptr_t>(&bone) &&
                view.BoneBlockOwner(block,owner,object) && owner == 7 && object.generation && before == 3.5f && after == 7.5f;
        }
        if (*block.storageType == typeid(mdl::BoneKey)) {
            uint32_t value = 0;
            std::memcpy(&value, block.after.data() + 6 * sizeof(mdl::BoneKey) + offsetof(mdl::BoneKey, frame), sizeof(value));
            unsigned owner = UINT_MAX;
            MmsObjectRef object{};
            poolCaptured = value == 99 && block.sourceIdentity != reinterpret_cast<uintptr_t>(keys) &&
                view.BoneBlockOwner(block,owner,object) && owner == 7 && object.generation &&
                block.sourceCapacityBytes == 8 * sizeof(mdl::BoneKey);
        }
        if (*block.storageType == typeid(mdl::DisplayKey))
            displayCaptured = block.changedPointers == std::vector<size_t>{2 * sizeof(mdl::DisplayKey) + offsetof(mdl::DisplayKey, ikStates)};
        // Runs cover every changed byte and exclude every equal byte; before
        // and after include unchanged context for semantic field validation.
        size_t cursor = 0;
        for (const auto span : block.changed) {
            Check(span.bytes && span.offset >= cursor && span.bytes <= block.after.size() - span.offset,
                  "invalid captured span bounds");
            for (; cursor < span.offset; ++cursor) Check(block.before[cursor] == block.after[cursor], "missed edit byte");
            for (; cursor < span.offset + span.bytes; ++cursor) Check(block.before[cursor] != block.after[cursor], "unchanged edit byte");
        }
        for (; cursor < block.after.size(); ++cursor) Check(block.before[cursor] == block.after[cursor], "missed trailing edit byte");
    }
    Check(pointers == 3 && boneCaptured && poolCaptured && displayCaptured,
          "write capture lost source identity or null/free-slot pointer edits");
    Check(state->currentFrame == 30 && bone.trans[0] == 3.5f && keys[6].frame == 0 &&
          !accessory.mesh && !display[2].ikStates && material.Diffuse.r == .6f,
          "capture changed native authoring");
    // A change to a block absent from the edit must invalidate the candidate.
    const auto textByte = *reinterpret_cast<const unsigned char*>(savedName);
    *reinterpret_cast<unsigned char*>(const_cast<wchar_t*>(savedName)) ^= 1;
    Check(!view.IsCurrent(edits), "write outside captured blocks was missed");
    *reinterpret_cast<unsigned char*>(const_cast<wchar_t*>(savedName)) = textByte;
    Check(view.IsCurrent(edits), "restored private bytes differ from captured image");
    root->now_frame = 32;
    Check(!view.IsCurrent(edits), "captured block changed after preparation");
    view.DiscardChanges();
    Check(!view.IsCurrent(edits) && !view.IsCurrent(pristine) && !view.HasChanges() &&
          root->now_frame == 30 && publishedModel->bone_current_data == bones,
          "discard did not retire prepared edits");
    const auto unchanged = view.CaptureEdits();
    view.Refresh(snapshot(1, 2));
    Check(!view.IsCurrent(unchanged), "identical refresh revived an earlier transaction");
    plugins::LegacySceneMemoryView peerView;
    peerView.Refresh(snapshot(1, 2));
    Check(!peerView.IsCurrent(view.CaptureEdits()), "cross-view edit identity accepted");
    bool editWrongThread = false;
    std::thread editWorker([&] {
        try { (void)view.IsCurrent(edits); } catch (const std::runtime_error&) { editWrongThread = true; }
    });
    editWorker.join(); Check(editWrongThread, "edit validation escaped owner thread");
    // Frozen edits remain inspectable after publication or source retirement.
    Check(edits.Blocks().size() == 7 && pointers == 3, "edit capture borrowed mutable view storage");
    plugins::LegacySceneMemoryEdits retiredEdits;
    {
        plugins::LegacySceneMemoryView temporary;
        temporary.Refresh(snapshot(1, 2));
        static_cast<mmp::MMDMainData*>(temporary.Root())->now_frame = 81;
        retiredEdits = temporary.CaptureEdits();
    }
    int capturedFrame = 0;
    std::memcpy(&capturedFrame, retiredEdits.Blocks()[0].after.data() + offsetof(mmp::MMDMainData, now_frame), sizeof(capturedFrame));
    Check(capturedFrame == 81 && !view.IsCurrent(retiredEdits), "edit images did not survive owner retirement");
    pool[6].frame_no = 99; // A free slot beyond the original authored extent.
    Check(view.HasChanges() && keys[6].frame == 0, "free-slot edit detection and source isolation");
    expectRejected(snapshot(1, 3), "refresh discarded uncommitted pool edits");
    view.DiscardChanges(); Check(!view.HasChanges() && pool[6].frame_no == 0, "discard restores whole capacity");
    publishedModel->bone_current_data = reinterpret_cast<mmp::BoneCurrentData*>(UINT_PTR{1});
    Check(view.HasChanges(), "pointer tampering detection must not follow the pointer");
    view.DiscardChanges(); Check(publishedModel->bone_current_data == bones, "pointer discard used untrusted graph");
    auto corrupt = snapshot(1, 3);
    const_cast<MMDAppState&>(corrupt->Root()).modelSlots[7] = reinterpret_cast<void*>(UINT_PTR{1});
    expectRejected(std::move(corrupt), "unowned staging pointer accepted");
    caps.models[7].bones = 16;
    view.Refresh(snapshot(1, 2));
    Check(root->model_data[7] == publishedModel && &publishedModel->bone_keyframe_pool[0] == pool &&
          pool[7].frame_no == 30 && !pool[15].frame_no && !view.HasChanges(),
          "capacity growth moved a retained pool or failed to clear the new tail");
    expectRejected(snapshot(1, 1), "stale revision accepted");
    expectRejected(snapshot(0, 99), "stale scene generation accepted");
    expectRejected(snapshot(1, 3, false),
                   "snapshot capabilities changed without retiring the view");
    auto otherOwner = std::make_unique<MMDAppState>();
    expectRejected(std::make_unique<plugins::LegacySceneMemory>(*otherOwner, plugins::LegacyMemoryCapacities{}, 1, 3, true),
                   "cross-application snapshot accepted");
    bool wrongThread = false;
    std::thread worker([&] { try { (void)view.Root(); } catch (const std::runtime_error&) { wrongThread = true; } });
    worker.join(); Check(wrongThread, "retained view escaped owner thread");
    keys[0].next = 0; display[0].next = 0;
    view.Refresh(snapshot(1, 3));
    Check(&publishedModel->bone_keyframe_pool[0] == pool && pool[7].frame_no == 0 && displayPool[3].frame_number == 0,
          "shrinking authored chains left stale reachable storage");
    // Exercise pointer classification beyond the now-shrunk authored extent.
    nativeDisplay[3].selectorStates = reinterpret_cast<mdl::BoneReference*>(UINT_PTR{7});
    const auto tailEdits = view.CaptureEdits();
    Check(tailEdits.Blocks().size() == 1 && tailEdits.Blocks()[0].snapshotCount == 1 &&
          tailEdits.Blocks()[0].changedPointers == std::vector<size_t>{3 * sizeof(mdl::DisplayKey) + offsetof(mdl::DisplayKey, selectorStates)},
          "zero tail pointer was not classified");
    view.DiscardChanges();
    view.Refresh(snapshot(2, 1));
    Check(view.Root() == root && root->model_data[7] != publishedModel && root->now_frame == 30 &&
          view.Descriptor().sceneGeneration == 2 && view.Descriptor().sceneRevision == 1 && !view.HasChanges(),
          "scene generation did not retire nested owners while keeping root stable");
    auto* anchor = reinterpret_cast<mmp::MMDMainData* const*>(view.Descriptor().rootPointerAddress);
    Check(*anchor == root, "retained descriptor root anchor");
    std::cout << "PASS retained view: stable nested pointers, pool growth/shrink, isolation, dirty rejection and generation retirement\n";
    std::cout << "PASS edit capture: owned images, all dirty blocks, source identity, null/free-slot pointers and stale rejection\n";
}
}
