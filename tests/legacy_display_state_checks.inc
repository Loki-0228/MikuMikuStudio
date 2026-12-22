static void CheckDisplayProjection(std::unique_ptr<plugins::LegacySceneMemory> snapshot, unsigned slot) {
    plugins::LegacySceneMemoryView view;
    view.Refresh(std::move(snapshot));
    auto* model = static_cast<mdl::ModelRecord*>(static_cast<MMDAppState*>(view.Root())->modelSlots[slot]);
    auto* keys = model->displayKeys;
    Check(keys && RangeBytes(view.Descriptor(),keys) == 8 * sizeof(*keys) && model->boneTrackActive,
          "display edit fixture needs a sparse chain, spare capacity and a playback column");
    const auto decode = [&](plugins::LegacyDisplayKeyProjection& projection, unsigned count) {
        const auto edits = view.CaptureEdits();
        Check(projection.Decode(view,edits) == MMS_OK && projection.batch.modelCount == 1 &&
              projection.batch.models && projection.batch.models->count == count && projection.batch.models->changes,
              "display edit did not resolve to one owned model and the expected number of columns");
        const auto& h = projection.batch.models->expected;
        const auto object = legacy_test::ModelMarks::Object(slot);
        Check(h.projectEpoch == 1 && h.sceneRevision == 23 && h.frame == -7 && h.modelSlot == slot &&
              h.object.id.lo == object.id.lo && h.object.id.hi == object.id.hi && h.object.generation == object.generation &&
              h.poolGeneration == 0x100000023ull && h.capacity == 8 && h.slotCount == 4 && h.keyCount == 3 &&
              h.ikCount == 2 && h.parentCount == 2, "display edit lost its frozen ABI owner or extent");
        return projection.batch.models->changes;
    };
    const auto verifyRow = [](const MmsDisplayKeyDeltaV1& delta, uint32_t field, uint32_t index,
                              const MmsRegisteredDisplayKeyV1& row) {
        Check(delta.field == field && delta.index == index && !delta.reserved &&
              !std::memcmp(&delta.expected,&row,sizeof(row)), "display column order or original registered row changed");
    };
    const MmsRegisteredDisplayKeyV1 root{0,0,2,3,0x80,0x41,MMS_DISPLAY_KEY_HAS_IK|MMS_DISPLAY_KEY_HAS_PARENTS,0};
    const MmsRegisteredDisplayKeyV1 tail{1,24,3,0,0,0,MMS_DISPLAY_KEY_HAS_IK,0};
    const MmsRegisteredDisplayKeyV1 middle{3,12,0,1,0,0,MMS_DISPLAY_KEY_HAS_PARENTS,0};

    // Neither child edit changes the display header block.
    keys[1].ikStates[1] = 1;
    plugins::LegacyDisplayKeyProjection ikOnly;
    const auto* ik = decode(ikOnly,1);
    verifyRow(*ik,MMS_DISPLAY_EDIT_IK,1,tail);
    Check(ik->before == 0xff && ik->after == 1, "IK-only edit did not preserve its raw previous byte");
    view.DiscardChanges();
    keys[0].selectorStates[0] = {-2,0};
    plugins::LegacyDisplayKeyProjection parentOnly;
    const auto* parent = decode(parentOnly,1);
    verifyRow(*parent,MMS_DISPLAY_EDIT_PARENT,0,root);
    Check(parent->beforeParent.modelIndex == -1 && parent->beforeParent.boneIndex == -1 &&
          parent->afterParent.modelIndex == -2 && !parent->afterParent.boneIndex,
          "two changed runs in one parent pair did not become a single signed delta");
    view.DiscardChanges();

    // Adjacent bytes can form a single run, even across two parent pairs.
    // Expected order is by slot (0,1,3), not by display chain (0,3,1).
    keys[0].visible = 0;
    keys[0].ikStates[0] = keys[0].ikStates[1] = 1;
    keys[0].selectorStates[0] = {-2,0};
    keys[0].selectorStates[1] = {-2,-1};
    keys[1].ikStates[1] = 0;
    keys[3].visible = 1;
    plugins::LegacyDisplayKeyProjection mixed;
    const auto* changes = decode(mixed,7);
    view.DiscardChanges();
    verifyRow(changes[0],MMS_DISPLAY_EDIT_VISIBLE,0,root);
    verifyRow(changes[1],MMS_DISPLAY_EDIT_IK,0,root);
    verifyRow(changes[2],MMS_DISPLAY_EDIT_IK,1,root);
    verifyRow(changes[3],MMS_DISPLAY_EDIT_PARENT,0,root);
    verifyRow(changes[4],MMS_DISPLAY_EDIT_PARENT,1,root);
    verifyRow(changes[5],MMS_DISPLAY_EDIT_IK,1,tail);
    verifyRow(changes[6],MMS_DISPLAY_EDIT_VISIBLE,0,middle);
    Check(changes[0].before == 0x80 && !changes[0].after && changes[1].before == 0x81 && changes[1].after == 1 &&
          !changes[2].before && changes[2].after == 1 && changes[5].before == 0xff && !changes[5].after &&
          !changes[6].before && changes[6].after == 1, "display delta kept a borrowed value or normalized the source");
    for (unsigned i = 0; i < 2; ++i) {
        const auto& d = changes[3+i];
        Check(d.beforeParent.modelIndex == -1 && d.beforeParent.boneIndex == (i ? 0 : -1) &&
              d.afterParent.modelIndex == -2 && d.afterParent.boneIndex == (i ? -1 : 0) &&
              !d.beforeObject.generation && !d.beforeObject.id.lo && !d.beforeObject.id.hi &&
              !d.afterObject.generation && !d.afterObject.id.lo && !d.afterObject.id.hi &&
              !d.beforeBone.lo && !d.beforeBone.hi && !d.afterBone.lo && !d.afterBone.hi,
              "inherit and ground columns require their exact pair and no fabricated target identity");
    }

    unsigned rejected = 0;
    const auto reject = [&](const char* why) {
        keys[0].ikStates[0] = 1;
        Check(plugins::LegacyDisplayKeyProjection{}.Decode(view,view.CaptureEdits()) != MMS_OK,why);
        view.DiscardChanges();
        Check(!view.HasChanges(), "discard retained an unauthorized display edit");
        ++rejected;
    };
    keys[0].allocated = 0; reject("a display edit authorized selection");
    keys[0].visible = 2; reject("a display edit created an invalid visibility flag");
    keys[0].ikStates[1] = 0xff; reject("a display edit created an invalid IK flag");
    keys[0].selectorStates[0] = {-3,0}; reject("an unknown parent sentinel acquired an identity");
    keys[0].reserved1[1] = 1; reject("a display edit authorized reserved bytes");
    keys[3].frame = 11; reject("a display edit authorized retiming");
    keys[3].previous = 1; reject("a display edit authorized a changed predecessor");
    keys[3].next = 0; reject("a display edit authorized unlinking");
    keys[2].visible = 1; reject("a display edit authorized a gap");
    keys[7].visible = 1; reject("a display edit authorized an unused tail slot");
    keys[3].ikStates = keys[1].ikStates; reject("a display edit authorized an IK pointer replacement");
    keys[0].selectorStates = keys[3].selectorStates; reject("a display edit authorized a parent pointer replacement");
    keys[0].selectorStates[0] = {254,0}; reject("a missing parent model acquired an identity");
    keys[0].selectorStates[0] = {int(slot),0}; reject("a known model without frozen bone IDs authorized a binding");
    model->boneTrackActive[0] = 1; reject("a playback array was mistaken for an IK column");
    model->boneKeys[0].allocated = 1; reject("a display edit authorized a bone selection");
    ++model->searchCursor; reject("a display edit authorized a registration cursor");
    std::cout << "PASS legacy display projection, child-only IK and parent, seven ordered deltas, "
              << rejected << " rejected mixed writes\n";
}

static void CheckRegisteredDisplayKeys() {
    constexpr uint32_t slot = 7;
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::BoneKey boneKeys[2]{};
    mdl::IkChain chains[2]{};
    mdl::BoneOrderEntry order[2]{};
    model->boneTable = bones; model->boneKeys = boneKeys; model->boneCount = 2;
    model->ikChains = chains; model->ikChainCount = 2;
    model->boneOrderTable = order; model->boneOrderCount = 2;
    state->currentFrame = -7;
    state->modelSlots[slot] = model.get();

    // The visible model and the fixture's ABI image deliberately disagree.
    mdl::DisplayKey decoy[1]{};
    decoy[0].visible = 7;
    model->displayKeys = decoy;
    auto samples = std::make_unique<MMDAppState>();
    auto remote = std::make_unique<mdl::ModelRecord>(*model);
    samples->currentFrame = state->currentFrame;
    samples->modelSlots[slot] = remote.get();
    mdl::DisplayKey keys[8]{};
    uint8_t rootIk[]{0x81,0}, tailIk[]{0,0xff}, insertedIk[]{1,1};
    mdl::BoneReference rootParents[]{{-1,-1},{-1,0}}, middleParents[]{{4,9},{5,13}};
    mdl::BoneReference insertedParents[]{{0,1},{-1,0}};
    remote->displayKeys = keys;
    keys[0].previous = 2; keys[0].next = 3;
    keys[0].visible = 0x80; keys[0].allocated = 0x41;
    keys[0].ikStates = rootIk; keys[0].selectorStates = rootParents;
    keys[3].frame = 12; keys[3].next = 1; keys[3].selectorStates = middleParents;
    keys[1].frame = 24; keys[1].previous = 3; keys[1].ikStates = tailIk;
    // A hole is not a key even if it contains old pointers and a cycle.
    keys[2].frame = 13; keys[2].next = 2; keys[2].allocated = 1;
    keys[2].ikStates = rootIk; keys[2].selectorStates = middleParents;
    struct Reader : legacy_test::ModelMarks {
        using Alter = void (*)(MmsDisplayKeySetV1&, MmsRegisteredDisplayKeyV1*, uint8_t*, MmsDisplayParentV1*);
        Alter alter = nullptr;
        uint32_t queries = 0, copies = 0;
        bool omit = false;
        MmsId ids[2]{{0xf123456789ull,0x5001},{0x912345678aull,0x5002}};
        static MmsResult MMS_CALL ReadWithIds(void* context, MmsLocalPoseViewV1* view,
                                               MmsLocalBonePoseV1* poses, uint32_t count, MmsId* ids) {
            if (auto r = ReadLocalBones(context,view,poses,count)) return r;
            if (count != 2 || !ids) return MMS_E_ARGUMENT;
            const auto& self = *static_cast<const Reader*>(static_cast<const legacy_test::ModelMarks*>(context));
            std::memcpy(ids,self.ids,sizeof(self.ids));
            return MMS_OK;
        }
        static MmsResult MMS_CALL Read(void* context, MmsDisplayKeySetV1* out,
                MmsRegisteredDisplayKeyV1* rows, uint32_t count, uint8_t* ik, uint32_t bytes,
                MmsDisplayParentV1* parents, uint32_t pairs) {
            auto& self = *static_cast<Reader*>(static_cast<legacy_test::ModelMarks*>(context));
            if (rows) ++self.copies; else ++self.queries;
            const auto r = self.omit ? ReadDisplayKeys(context,out,nullptr,0,nullptr,0,nullptr,0) :
                                      ReadDisplayKeys(context,out,rows,count,ik,bytes,parents,pairs);
            if (!r && self.alter) self.alter(*out,rows,ik,parents);
            return r;
        }
    } reader{{*samples,23}};
    plugins::LegacyMemoryCapacities limits;
    limits.models[slot] = {2,0,4,37};
    limits.models[slot].displayIdentity = 0x100000023ull;
    auto caps = reader.Bind(limits);
    caps.models[slot].display = caps.models[slot].displayIdentity = 0;
    caps.readDisplayKeys = Reader::Read;
    const auto capture = [&] {
        return std::make_unique<plugins::LegacySceneMemory>(*state,caps,11,23,false);
    };
    auto snapshot = capture();
    const auto* frozen = static_cast<const mdl::ModelRecord*>(snapshot->Root().modelSlots[slot])->displayKeys;
    Check(reader.queries == 1 && reader.copies == 1 && frozen && frozen != keys && frozen != decoy &&
          RangeBytes(snapshot->Descriptor(),frozen) == 4 * sizeof(*keys) &&
          frozen[0].previous == 2 && frozen[0].next == 3 && frozen[0].visible == 0x80 &&
          frozen[0].allocated == 0x41 && frozen[3].next == 1 && frozen[1].previous == 3 && !frozen[1].next &&
          !frozen[2].frame && !frozen[2].next && !frozen[2].allocated && !frozen[2].ikStates && !frozen[2].selectorStates,
          "display pool did not preserve reachable slots, root metadata and free gaps");
    Check(frozen[0].ikStates && frozen[0].ikStates != rootIk && frozen[0].ikStates[0] == 0x81 &&
          frozen[0].selectorStates && frozen[0].selectorStates != rootParents &&
          frozen[0].selectorStates[0].modelIndex == -1 && frozen[0].selectorStates[0].boneIndex == -1 &&
          frozen[0].selectorStates[1].modelIndex == -1 && !frozen[0].selectorStates[1].boneIndex &&
          !frozen[3].ikStates && frozen[3].selectorStates && frozen[3].selectorStates != middleParents &&
          frozen[3].selectorStates[1].modelIndex == 5 && frozen[3].selectorStates[1].boneIndex == 13 &&
          frozen[1].ikStates && frozen[1].ikStates != tailIk && frozen[1].ikStates[1] == 0xff &&
          !frozen[1].selectorStates, "display columns lost signed pairs, nulls or raw bytes");

    plugins::LegacySceneMemoryView view;
    view.Refresh(snapshot->CloneDetached());
    const auto current = [&] {
        return static_cast<mdl::ModelRecord*>(static_cast<MMDAppState*>(view.Root())->modelSlots[slot]);
    };
    auto* owner = current();
    auto* pool = owner->displayKeys;
    auto* ik = pool[1].ikStates;
    auto* parents = pool[3].selectorStates;
    Check(pool != frozen && ik != frozen[1].ikStates && parents != frozen[3].selectorStates &&
          RangeBytes(view.Descriptor(),ik) == sizeof(tailIk) &&
          RangeBytes(view.Descriptor(),parents) == sizeof(middleParents), "detached display buffers alias the snapshot");
    ik[1] = 1; parents[0].boneIndex = 3; pool[0].allocated = 0;
    const auto edits = view.CaptureEdits();
    Check(edits.Blocks().size() == 3 &&
          plugins::LegacyBoneKeyProjection{}.Decode(view,edits) == MMS_E_UNSUPPORTED &&
          tailIk[1] == 0xff && middleParents[0].boneIndex == 9 && keys[0].allocated == 0x41 &&
          frozen[1].ikStates[1] == 0xff && frozen[3].selectorStates[0].boneIndex == 9,
          "display writes escaped a detached view or acquired a bone edit owner");
    view.DiscardChanges();
    Check(!view.HasChanges() && ik[1] == 0xff && parents[0].boneIndex == 9 && pool[0].allocated == 0x41,
          "discard did not restore private display payloads");
    for (unsigned field = 0; field < 3; ++field) {
        if (field == 0) pool[0].visible = 0;
        if (field == 1) ik[1] = 1;
        if (field == 2) pool[0].selectorStates[0] = {-2,0};
        Check(plugins::LegacyDisplayKeyProjection{}.Decode(view,view.CaptureEdits()) != MMS_OK,
              "a detached display column acquired writeback authority");
        view.DiscardChanges();
    }

    const auto publish = [&] { view.Refresh(capture()->CloneDetached()); };
    auto& source = reader.pools[slot];
    source.displayCapacity = 8;
    uint8_t track[2]{};
    remote->boneTrackActive = track;
    CheckDisplayProjection(capture(),slot);
    {
        plugins::LegacySceneMemoryView a, b;
        a.Refresh(capture());
        b.Refresh(capture());
        const auto edit = [&](auto& view) {
            auto* root = static_cast<MMDAppState*>(view.Root());
            auto* pool = static_cast<mdl::ModelRecord*>(root->modelSlots[slot])->displayKeys;
            pool[1].ikStates[1] = 1;
            return pool;
        };
        auto* original = edit(a);
        edit(b);
        const auto past = a.CaptureEdits();
        plugins::LegacyDisplayKeyProjection projection;
        Check(projection.Decode(a,past) == MMS_OK && projection.Decode(b,past) == MMS_E_STALE &&
              !projection.batch.modelCount, "a display batch was replayed into a different view");
        a.DiscardChanges();
        Check(edit(a) == original && projection.Decode(a,past) == MMS_E_STALE,
              "identical bytes after discard revived a previous callback");
        const auto current = a.CaptureEdits();
        a.DiscardChanges();
        const auto clean = a.CaptureEdits();
        a.Refresh(capture());
        Check(!a.OwnsEdits(clean) && edit(a) == original && projection.Decode(a,current) == MMS_E_STALE &&
              projection.Decode(a,a.CaptureEdits()) == MMS_OK,
              "display refresh did not invalidate a previous callback at the same address");
        std::cout << "PASS display batch rejects different owner, discard and same-address refresh\n";
    }
    remote->boneTrackActive = nullptr;
    Check(keys[0].visible == 0x80 && keys[0].allocated == 0x41 && rootIk[0] == 0x81 && !rootIk[1] &&
          rootParents[0].modelIndex == -1 && rootParents[0].boneIndex == -1 && tailIk[1] == 0xff &&
          !track[0] && !boneKeys[0].allocated && decoy[0].visible == 7, "projection changed the fixture source");
    {
        // A binding references the captured model and bone on each side.
        // Removing the binding still requires the source bone's identity.
        reader.alter = [](auto&,auto*,auto*,auto* p) { if (p) p[0] = {7,0}; };
        plugins::LegacySceneMemoryView bound;
        const auto column = [&]() -> mdl::BoneReference& {
            auto* root = static_cast<MMDAppState*>(bound.Root());
            return static_cast<mdl::ModelRecord*>(root->modelSlots[slot])->displayKeys[0].selectorStates[0];
        };
        bound.Refresh(capture());
        column() = {-1,0};
        Check(plugins::LegacyDisplayKeyProjection{}.Decode(bound,bound.CaptureEdits()) != MMS_OK,
              "an unbind accepted a missing source bone identity");
        bound.DiscardChanges();
        caps.readLocalBonesWithIds = Reader::ReadWithIds;
        bound.Refresh(capture());
        caps.readLocalBonesWithIds = nullptr;
        reader.alter = nullptr;
        const auto first = reader.ids[0], second = reader.ids[1];
        reader.ids[0] = reader.ids[1] = {};
        column() = {int(slot),1};
        plugins::LegacyDisplayKeyProjection projection;
        Check(projection.Decode(bound,bound.CaptureEdits()) == MMS_OK && projection.batch.modelCount == 1 &&
              projection.batch.models && projection.batch.models->count == 1 && projection.batch.models->changes,
              "parent-only projection could not recover the original model or bone identity");
        const auto& d = *projection.batch.models->changes;
        const auto object = legacy_test::ModelMarks::Object(slot);
        Check(d.field == MMS_DISPLAY_EDIT_PARENT && !d.index && !d.expected.slot &&
              d.beforeParent.modelIndex == int(slot) && !d.beforeParent.boneIndex &&
              d.afterParent.modelIndex == int(slot) && d.afterParent.boneIndex == 1 &&
              !std::memcmp(&d.beforeObject,&object,sizeof(object)) && !std::memcmp(&d.afterObject,&object,sizeof(object)) &&
              !std::memcmp(&d.beforeBone,&first,sizeof(first)) && !std::memcmp(&d.afterBone,&second,sizeof(second)),
              "parent projection re-resolved the live slot or mixed up the two frozen bone IDs");
        bound.DiscardChanges();
        column() = {int(slot),2};
        Check(plugins::LegacyDisplayKeyProjection{}.Decode(bound,bound.CaptureEdits()) != MMS_OK,
              "a parent bone beyond the captured model extent acquired an identity");
        bound.DiscardChanges();
        std::cout << "PASS legacy display parent binding, frozen source and target identities, missing IDs and bounds\n";
    }
    keys[0].next = 7; keys[7].frame = 6; keys[7].next = 3; keys[3].previous = 7;
    keys[7].ikStates = insertedIk; keys[7].selectorStates = insertedParents;
    tailIk[1] = 0x82; middleParents[0].boneIndex = 24;
    publish();
    Check(current() == owner && owner->displayKeys == pool && RangeBytes(view.Descriptor(),pool) == 8 * sizeof(*keys) &&
          pool[7].next == 3 && pool[7].ikStates && pool[7].ikStates != ik && pool[7].selectorStates &&
          pool[7].selectorStates != parents && pool[1].ikStates == ik && ik[1] == 0x82 &&
          pool[3].selectorStates == parents && parents[0].boneIndex == 24 &&
          frozen[0].next == 3 && frozen[1].ikStates[1] == 0xff && frozen[3].selectorStates[0].boneIndex == 9,
          "growth and sparse insertion must retain column identity by slot, not row order");
    ++source.displayGeneration;
    publish();
    Check(current() == owner && owner->displayKeys != pool && owner->displayKeys[1].ikStates != ik &&
          owner->displayKeys[3].selectorStates != parents, "a replacement display pool retained stale private ranges");
    pool = owner->displayKeys;
    keys[0].next = 3; keys[3].previous = 0;
    source.displayCapacity = 4;
    publish();
    Check(current() == owner && owner->displayKeys != pool &&
          RangeBytes(view.Descriptor(),owner->displayKeys) == 4 * sizeof(*keys),
          "display shrink left the previous extent exposed");

    unsigned rejected = 0;
    const auto reject = [&](const char* why, Reader::Alter alter = nullptr) {
        const auto clean = view.CaptureEdits();
        reader.alter = alter;
        try { publish(); }
        catch (const std::runtime_error&) {
            reader.alter = nullptr;
            Check(view.IsCurrent(clean), "failed display read replaced the old publication");
            ++rejected;
            return;
        }
        throw std::runtime_error(why);
    };
    caps.readDisplayKeys = nullptr;
    reject("accepted a missing display service");
    caps.readDisplayKeys = Reader::Read;
    reader.omit = true;
    reject("accepted omitted display rows");
    reader.omit = false;
    reject("accepted wrong display owner", [](auto& h,auto*,auto*,auto*) { ++h.object.generation; });
    reject("accepted wrong display project", [](auto& h,auto*,auto*,auto*) { ++h.projectEpoch; });
    reject("accepted wrong display revision", [](auto& h,auto*,auto*,auto*) { ++h.sceneRevision; });
    reject("accepted wrong display frame", [](auto& h,auto*,auto*,auto*) { ++h.frame; });
    reject("accepted stale display pool", [](auto& h,auto*,auto*,auto*) { ++h.poolGeneration; });
    reject("accepted replaced display pool", [](auto& h,auto* r,auto*,auto*) { if (r) ++h.poolGeneration; });
    reject("accepted changed display capacity", [](auto& h,auto* r,auto*,auto*) { if (r) ++h.capacity; });
    reject("accepted invalid display extent", [](auto& h,auto*,auto*,auto*) { --h.slotCount; });
    reject("accepted wrong IK width", [](auto& h,auto*,auto*,auto*) { ++h.ikCount; });
    reject("accepted wrong parent width", [](auto& h,auto*,auto*,auto*) { ++h.parentCount; });
    reject("accepted reserved display header", [](auto& h,auto*,auto*,auto*) { ++h.reserved; });
    reject("accepted reserved display row", [](auto&,auto* r,auto*,auto*) { if (r) ++r[0].reserved; });
    reject("accepted unknown display flag", [](auto&,auto* r,auto*,auto*) { if (r) r[0].flags |= 0x80; });
    reject("accepted undeclared IK bytes", [](auto&,auto*,auto* b,auto*) { if (b) b[2] = 1; });
    reject("accepted undeclared parent pair", [](auto&,auto*,auto*,auto* p) { if (p) p[4].boneIndex = -1; });
    reject("accepted nonzero display root", [](auto&,auto* r,auto*,auto*) { if (r) r[0].frame = 1; });
    reject("accepted invalid root predecessor", [](auto& h,auto* r,auto*,auto*) { if (r) r[0].previous = h.capacity; });
    reject("accepted mismatched display slot", [](auto&,auto* r,auto*,auto*) { if (r) r[1].slot = 2; });
    reject("accepted display cycle", [](auto&,auto* r,auto*,auto*) { if (r) r[2].next = 3; });
    reject("accepted broken display backlink", [](auto&,auto* r,auto*,auto*) { if (r) r[2].previous = 0; });
    reject("accepted unordered display frames", [](auto&,auto* r,auto*,auto*) { if (r) r[2].frame = 12; });
    keys[0].next = 4;
    reject("accepted display service error");
    remote->displayKeys = nullptr;
    publish();
    Check(current() == owner && !owner->displayKeys, "empty ABI pool fell back to the source decoy");
    reject("accepted nonzero identity on an empty display pool", [](auto& h,auto*,auto*,auto*) { ++h.poolGeneration; });
    std::cout << "PASS ABI display keys, sparse slots, independent payloads, growth, replacement, shrink and "
              << rejected << " rejected samples\n";
}
