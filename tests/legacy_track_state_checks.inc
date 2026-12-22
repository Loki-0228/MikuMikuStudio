static void CheckPlaybackTracks() {
    constexpr unsigned slot = 3;
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    state->modelSlots[slot] = model.get();
    state->currentFrame = -7;
    mdl::BoneRecord bones[3]{};
    mdl::MorphRecord morphs[3]{};
    mdl::BoneKey boneKeys[3]{};
    mdl::MorphKey morphKeys[3]{};
    model->boneCount = model->morphCount = 2;
    model->boneTable = bones; model->morphs = morphs;
    model->boneKeys = boneKeys; model->morphKeys = morphKeys;
    // The source layout always offers four non-null decoys. Only the ABI
    // knows which columns exist and the actual raw playback values.
    uint32_t decoy[3]{8,8,8};
    uint8_t decoyActive[3]{1,1,1};
    model->boneKeyCursors = model->morphKeyCursors = decoy;
    model->boneTrackActive = model->morphTrackActive = decoyActive;
    model->displayKeyCursor = 8; model->displayTrackActive = 1;
    model->searchCursor = 8;
    auto remote = std::make_unique<mdl::ModelRecord>(*model);
    auto samples = std::make_unique<MMDAppState>();
    samples->currentFrame = state->currentFrame;
    samples->modelSlots[slot] = remote.get();
    uint32_t bc[3]{0,UINT32_MAX,2}, mc[3]{0x80000000u,1,0};
    uint8_t ba[3]{0x81,0,1}, ma[3]{0,0xff,0x42};
    remote->boneKeyCursors = bc; remote->boneTrackActive = ba;
    remote->morphKeyCursors = mc; remote->morphTrackActive = ma;
    remote->displayKeyCursor = 0x80000001u; remote->displayTrackActive = 0x82;
    remote->searchCursor = -1;
    struct Reader : legacy_test::ModelMarks {
        using Alter = void (*)(MmsPoseTrackViewV1&, MmsPoseTrackStateV1*);
        Alter alter = nullptr;
        unsigned calls = 0;
        bool omit = false;
        MmsResult status = MMS_OK;
        static MmsResult MMS_CALL ReadTracks(void* context, MmsPoseTrackViewV1* view,
                                             MmsPoseTrackStateV1* rows, uint32_t capacity) {
            auto& self = *static_cast<Reader*>(static_cast<legacy_test::ModelMarks*>(context));
            ++self.calls;
            if (auto r = ReadTrackStates(context, view, self.omit ? nullptr : rows, self.omit ? 0 : capacity))
                return r;
            if (capacity != view->boneCount + view->morphCount || (!capacity && rows)) return MMS_E_ARGUMENT;
            if (self.alter) self.alter(*view, rows);
            return self.status;
        }
    } reader{{*samples, 23}};
    plugins::LegacyMemoryCapacities limits;
    limits.models[slot] = {3,3,0,37,53};
    auto caps = reader.Bind(limits);
    caps.readTrackStates = Reader::ReadTracks;
    const auto capture = [&](bool geometry = true) {
        return std::make_unique<plugins::LegacySceneMemory>(*state,caps,11,23,geometry);
    };
    auto frozen = capture();
    const auto* saved = static_cast<const mdl::ModelRecord*>(frozen->Root().modelSlots[slot]);
    Check(reader.calls == 1 && saved->boneKeyCursors && saved->boneTrackActive &&
          saved->morphKeyCursors && saved->morphTrackActive && saved->boneKeyCursors != bc &&
          saved->boneTrackActive != ba && saved->morphKeyCursors != mc && saved->morphTrackActive != ma &&
          !saved->boneKeyCursors[0] && saved->boneTrackActive[0] == 0x81 &&
          saved->boneKeyCursors[1] == UINT32_MAX && !saved->boneTrackActive[1] &&
          saved->morphKeyCursors[0] == 0x80000000u && !saved->morphTrackActive[0] &&
          saved->morphKeyCursors[1] == 1 && saved->morphTrackActive[1] == 0xff &&
          saved->displayKeyCursor == 0x80000001u && saved->displayTrackActive == 0x82 && saved->searchCursor == -1,
          "one playback read must preserve raw slots and independent activity bytes");

    plugins::LegacySceneMemoryView view;
    view.Refresh(capture());
    auto* root = static_cast<MMDAppState*>(view.Root());
    const auto current = [&] { return static_cast<mdl::ModelRecord*>(root->modelSlots[slot]); };
    auto* copy = current();
    ++copy->boneKeyCursors[0]; ++copy->morphKeyCursors[0];
    ++copy->boneTrackActive[0]; ++copy->morphTrackActive[0];
    const auto edits = view.CaptureEdits();
    Check(edits.Blocks().size() == 4 && !bc[0] && ma[0] == 0 && decoy[0] == 8 && decoyActive[0] == 1,
          "private track edits escaped the four projected ranges");
    for (const auto& block : edits.Blocks()) {
        unsigned owner = UINT_MAX;
        MmsObjectRef object{};
        MmsLocalMorphViewV1 weights{};
        MmsMorphKeySetV1 keys{};
        Check(!view.BoneBlockOwner(block,owner,object) && !view.MorphBlockOwner(block,weights) &&
              !view.MorphKeyBlockOwner(block,keys), "read-only tracks acquired a writable pose owner");
    }
    view.DiscardChanges();
    // The display pair lives in the model block, which also carries the
    // key reachability bitmap. A legitimate key edit must not authorize it.
    copy->boneKeys[0].allocated = 1;
    Check(plugins::LegacyBoneKeyProjection{}.Decode(view,view.CaptureEdits()) == MMS_OK,
          "the control key selection must be accepted on its own");
    copy->searchCursor = 3;
    Check(plugins::LegacyBoneKeyProjection{}.Decode(view,view.CaptureEdits()) == MMS_E_UNSUPPORTED &&
          remote->searchCursor == -1 && model->searchCursor == 8,
          "a key selection authorized a write to the shared registration cursor");
    copy->searchCursor = saved->searchCursor;
    copy->displayKeyCursor = 0;
    Check(plugins::LegacyBoneKeyProjection{}.Decode(view,view.CaptureEdits()) == MMS_E_UNSUPPORTED &&
          remote->displayKeyCursor == 0x80000001u && model->displayKeyCursor == 8,
          "a key edit authorized a display cursor write");
    copy->displayKeyCursor = saved->displayKeyCursor;
    copy->displayTrackActive = 0;
    Check(plugins::LegacyBoneKeyProjection{}.Decode(view,view.CaptureEdits()) == MMS_E_UNSUPPORTED &&
          remote->displayKeyCursor == 0x80000001u && remote->displayTrackActive == 0x82 &&
          model->displayKeyCursor == 8 && model->displayTrackActive == 1 && !boneKeys[0].allocated,
          "a private display activity edit escaped with a key selection");
    view.DiscardChanges();
    Check(copy->displayKeyCursor == 0x80000001u && copy->displayTrackActive == 0x82 && !copy->boneKeys[0].allocated,
          "discard lost the display sample or retained an unrelated key edit");
    auto* oldBone = copy->boneKeyCursors;
    auto* oldMorph = copy->morphTrackActive;
    remote->searchCursor = 3001;
    view.Refresh(capture()->CloneDetached());
    Check(current() == copy && copy->searchCursor == 3001 && saved->searchCursor == -1 &&
          copy->displayKeyCursor == saved->displayKeyCursor && copy->displayTrackActive == saved->displayTrackActive,
          "the shared registration cursor must refresh independently of playback and the editor frame");
    std::cout << "PASS registration cursor, signed bits, same-frame readback and mixed write rejection\n";
    bc[0] = 17; ma[0] = 0x80;
    remote->displayKeyCursor = UINT32_MAX; remote->displayTrackActive = 0;
    view.Refresh(capture()->CloneDetached());
    Check(current() == copy && copy->boneKeyCursors == oldBone && copy->morphTrackActive == oldMorph &&
          copy->displayKeyCursor == UINT32_MAX && !copy->displayTrackActive &&
          saved->displayKeyCursor == 0x80000001u && saved->displayTrackActive == 0x82 &&
          oldBone[0] == 17 && oldMorph[0] == 0x80 && saved->boneKeyCursors[0] == 0 && !saved->morphTrackActive[0],
          "playback can change without a scene revision and must not mutate old snapshots");
    ++reader.pools[slot].generation;
    view.Refresh(capture()->CloneDetached());
    Check(copy->boneKeyCursors != oldBone && copy->morphTrackActive == oldMorph,
          "replacing the bone pool must retire only its playback columns");
    oldBone = copy->boneKeyCursors;
    ++reader.pools[slot].morphGeneration;
    view.Refresh(capture()->CloneDetached());
    Check(copy->boneKeyCursors == oldBone && copy->morphTrackActive != oldMorph,
          "replacing the morph pool must retire only its playback columns");
    for (unsigned count : {3u,1u,2u}) {
        model->boneCount = model->morphCount = remote->boneCount = remote->morphCount = count;
        view.Refresh(capture()->CloneDetached());
        Check(current() == copy && RangeBytes(view.Descriptor(),copy->boneKeyCursors) == count * sizeof(uint32_t) &&
              RangeBytes(view.Descriptor(),copy->boneTrackActive) == count &&
              RangeBytes(view.Descriptor(),copy->morphKeyCursors) == count * sizeof(uint32_t) &&
              RangeBytes(view.Descriptor(),copy->morphTrackActive) == count &&
              copy->boneKeyCursors[count-1] == bc[count-1] && copy->morphTrackActive[count-1] == ma[count-1],
              "playback ranges did not follow the model's current track counts");
    }

    unsigned rejected = 0;
    const auto reject = [&](const char* reason, Reader::Alter alter = nullptr) {
        reader.alter = alter;
        try { (void)capture(false); }
        catch (const std::runtime_error&) { ++rejected; reader.alter = nullptr; return; }
        throw std::runtime_error(reason);
    };
    caps.readTrackStates = nullptr;
    reject("accepted a missing track service");
    caps.readTrackStates = Reader::ReadTracks;
    reader.status = MMS_E_NOT_READY;
    reject("accepted failed track read");
    reader.status = MMS_OK;
    reader.omit = true;
    reject("accepted omitted track rows");
    reader.omit = false;
    reject("accepted short track header", [](auto& v,auto*) { --v.h.size; });
    reject("accepted unsupported track contract", [](auto& v,auto*) { ++v.h.minor; });
    reject("accepted another track object", [](auto& v,auto*) { ++v.object.id.hi; });
    reject("accepted stale track owner", [](auto& v,auto*) { ++v.object.generation; });
    reject("accepted another model slot", [](auto& v,auto*) { ++v.modelSlot; });
    reject("accepted stale track project", [](auto& v,auto*) { ++v.projectEpoch; });
    reject("accepted stale track revision", [](auto& v,auto*) { --v.sceneRevision; });
    reject("accepted another track frame", [](auto& v,auto*) { ++v.frame; });
    reject("accepted stale bone pool", [](auto& v,auto*) { ++v.bonePoolGeneration; });
    reject("accepted stale morph pool", [](auto& v,auto*) { ++v.morphPoolGeneration; });
    reject("accepted orphaned display pool", [](auto& v,auto*) { ++v.displayPoolGeneration; });
    reject("accepted reserved track extension", [](auto& v,auto*) { ++v.reserved2; });
    reject("accepted swapped track boundaries", [](auto& v,auto*) { ++v.boneCount; --v.morphCount; });
    reject("accepted unknown track flag", [](auto& v,auto*) { v.flags |= 0x10; });
    reject("accepted reserved track header", [](auto& v,auto*) { ++v.reserved; });
    reject("accepted first reserved display byte", [](auto& v,auto*) { ++v.display.reserved[0]; });
    reject("accepted second reserved display byte", [](auto& v,auto*) { ++v.display.reserved[1]; });
    reject("accepted third reserved display byte", [](auto& v,auto*) { ++v.display.reserved[2]; });
    reject("accepted reserved track byte", [](auto&,auto* rows) { rows[3].reserved[2] = 1; });
    reject("accepted undeclared cursor", [](auto& v,auto*) { v.flags &= ~MMS_POSE_HAS_BONE_CURSORS; });
    reject("accepted undeclared active byte", [](auto& v,auto*) { v.flags &= ~MMS_POSE_HAS_MORPH_ACTIVE; });
    remote->boneTrackActive = nullptr;
    remote->morphKeyCursors = nullptr;
    auto partial = capture(false);
    const auto* columns = static_cast<const mdl::ModelRecord*>(partial->Root().modelSlots[slot]);
    Check(columns->boneKeyCursors && columns->boneKeyCursors[0] == 17 && !columns->boneTrackActive &&
          !columns->morphKeyCursors && columns->morphTrackActive && columns->morphTrackActive[0] == 0x80,
          "a partial playback sample invented or lost a column in the compact view");
    remote->boneKeyCursors = nullptr;
    remote->morphTrackActive = nullptr;
    view.Refresh(capture()->CloneDetached());
    Check(!copy->boneKeyCursors && !copy->boneTrackActive && !copy->morphKeyCursors && !copy->morphTrackActive,
          "an empty playback sample borrowed the source layout's decoy arrays");
    model->morphCount = remote->morphCount = 0;
    reject("accepted orphaned morph activity", [](auto& v,auto*) { v.flags |= MMS_POSE_HAS_MORPH_ACTIVE; });
    reject("accepted orphaned morph pool", [](auto& v,auto*) { ++v.morphPoolGeneration; });
    model->boneCount = remote->boneCount = 0;
    remote->displayKeyCursor = 0; remote->displayTrackActive = 0x80;
    const auto previousCalls = reader.calls;
    auto displayOnly = capture(false);
    const auto* header = static_cast<const mdl::ModelRecord*>(displayOnly->Root().modelSlots[slot]);
    Check(reader.calls == previousCalls + 1 && !header->displayKeyCursor && header->displayTrackActive == 0x80 &&
          !header->boneKeyCursors && !header->boneTrackActive && !header->morphKeyCursors && !header->morphTrackActive,
          "display state must survive a zero-row query without inventing other playback tracks");
    std::cout << "PASS ABI display playback, zero-row header and rejected mixed key writes\n";
    std::cout << "PASS ABI playback tracks, raw cursors, missing columns, refreshed ranges, detached isolation and "
              << rejected << " rejected samples\n";
}
