void SeedOrdinaryDisplayPool(Environment& f) {
    auto& model = *f.model;
    model.displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(1);
    Check(model.displayKeys != nullptr, "allocate the ordinary display root");
    model.ikChains = &f.displayIk;
    model.ikChainCount = 1;
    f.displayIk.targetBone = 1;
    f.displayIk.enabled = 1;
    model.boneOrderTable = &f.displayParent;
    model.boneOrderCount = 1;
    f.displayParent = {-1,0,0,-1,0};
    auto& key = model.displayKeys[0];
    key.visible = 1;
    key.allocated = 0xfe;
    key.ikStates = f.displayFlags;
    key.selectorStates = f.displayParents;

    // A valid external target need not own a display pool of its own.
    f.displayTarget = std::make_unique<mdl::ModelRecord>();
    auto& target = *f.displayTarget;
    target.boneCount = 2;
    target.boneTable = f.targetBones;
    target.boneSelection = f.targetSelection;
    target.boneKeys = mdl::BoneKeyPoolCreate(2);
    Check(target.boneKeys != nullptr, "allocate the target model bone roots");
    for (unsigned i = 0; i < target.boneCount; ++i) {
        auto& bone = target.boneTable[i];
        bone.type = mdl::BoneType::RotateMove;
        bone.parent = bone.tailBone = bone.slotIndex = -1;
        bone.rotQuat[3] = target.boneKeys[i].rotation[3] = 1;
    }
    target.loadComplete = 1;
    f.app->ModelSlot(3) = reinterpret_cast<unsigned char*>(&target);
}

void CheckOrdinaryDisplayPool(Environment& f, bool loaded) {
    constexpr UINT displayProbe = WM_APP + 0x522, displayCommand = 0x8690;
    constexpr unsigned priorSteps = poseSteps + bonePoolSteps + morphSteps + growthSteps;
    struct State { unsigned char visible, ik; int parent, bone; };
    constexpr State stages[] = {
        {1,1,-1,0},
        {0,1,-1,0},  // Only the registered key header differs.
        {0,0,-1,0},  // Only a child IK array differs.
        {0,0,-2,0},  // Only a child parent array differs.
        {0,0,3,1},   // Explicit model and non-root bone in another slot.
        {1,1,-1,-1}, // All three allocations change in one callback.
    };
    static_assert(ARRAYSIZE(stages) == displaySteps + 1);
    auto& model = *f.model;
    auto& history = *plugins::NativeHistory(f.app.get());
    const auto generation = mdl::KeyPoolIdentity(model.displayKeys);
    const auto verify = [&](unsigned step, unsigned total) {
        const auto [visible, ik, parent, bone] = stages[step];
        const auto& key = model.displayKeys[0];
        if (history.UndoCount() != priorSteps + step || history.RedoCount() != total - step)
            std::cerr << "Display key step " << step << "/" << total << " loaded=" << loaded
                      << " undo=" << history.UndoCount() << " redo=" << history.RedoCount()
                      << " revision=" << f.app->SceneRevision() << '\n';
        Check(history.UndoCount() == priorSteps + step && history.RedoCount() == total - step,
              "a handled display edit must occupy one shared history entry");
        Check(generation && mdl::KeyPoolIdentity(model.displayKeys) == generation &&
              !key.frame && !key.previous && !key.next && key.allocated == 0xfe &&
              key.ikStates == f.displayFlags && key.selectorStates == f.displayParents &&
              key.visible == visible && key.ikStates[0] == ik &&
              key.selectorStates[0].modelIndex == parent && key.selectorStates[0].boneIndex == bone,
              "ordinary display edit changed the wrong key, selection, column or storage");
        Check(!f.app->CurrentFrame() && model.loadComplete == visible && f.displayIk.enabled == ik &&
              f.displayParent.linkedModel == parent && f.displayParent.linkedBone == bone &&
              !f.displayParent.windowStart && !f.displayParent.windowEnd,
              "display root and live visibility, IK and parent disagree");
        Check(model.maxFrame == 31 && f.app->state.lastRegisteredFrame == 31 && model.searchCursor == 4 &&
              f.bones[0].trans[0] == 5.25f && model.boneKeys[0].position[0] == 5.25f &&
              model.morphKeys[1].value == .375f && f.morphs[1].value == -.5f && !f.dirty[0] && !f.dirty[1],
              "display callback changed another track, live pose, extent or cursor");
        if (loaded) {
            const auto sample = uint64_t(SendMessageW(f.window, displayProbe, 0, 0));
            Check(uint8_t(sample) == visible && uint8_t(sample >> 8) == ik &&
                  uint8_t(sample >> 16) == uint8_t(parent) && uint8_t(sample >> 24) == uint8_t(bone) &&
                  (sample >> 32) == 0xfe, "fresh configuration_keyframe disagrees with host history");
        }
    };
    verify(0, loaded ? 0 : displaySteps);
    for (unsigned step = 1; step <= displaySteps; ++step) {
        if (loaded)
            Check(SendMessageW(f.window, WM_COMMAND, displayCommand + step - 1, 0) == 0x731,
                  "ordinary display configuration command");
        else
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), true), "redo display edit after unload");
        verify(step, loaded ? step : displaySteps);
    }
    for (unsigned step = displaySteps; step; --step) {
        Check(TryOrdinaryLegacySceneHistory(f.app.get(), false), "undo display configuration command");
        verify(step - 1, displaySteps);
        if (loaded && step == displaySteps) {
            const auto revision = f.app->SceneRevision();
            Check(SendMessageW(f.window, displayProbe, 1, 0) == 0x731, "non-command display callback");
            verify(step - 1, displaySteps);
            for (UINT action = displaySteps; action <= 16; ++action) {
                Check(SendMessageW(f.window, WM_COMMAND, displayCommand + action, 0) == (action == 16 ? 0 : 0x731),
                      "invalid or unhandled display key callback");
                verify(step - 1, displaySteps);
                Check(f.app->SceneRevision() == revision, "rejected display edit advanced scene revision");
            }
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), true), "rejected display edits consumed redo");
            verify(step, displaySteps);
            Check(TryOrdinaryLegacySceneHistory(f.app.get(), false), "restore display history position");
            verify(step - 1, displaySteps);
        }
    }
}
