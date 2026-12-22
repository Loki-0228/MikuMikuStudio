static void CheckRegisteredMorphKeys() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    state->currentFrame = -7;
    state->modelSlots[4] = model.get();
    mdl::MorphRecord weights[2]{};
    weights[1].value = .375f;
    mdl::MorphKey keys[9]{};
    keys[0].next = 5;
    keys[1].next = 3;
    keys[5] = {8, 0, 0, .625f, 1};
    keys[3] = {12, 1, 0, 1.25f, 0};
    model->morphCount = 2;
    model->morphs = weights;
    model->morphKeys = keys;

    struct Reader : legacy_test::ModelMarks {
        using Alter = void (*)(MmsMorphKeySetV1&, MmsRegisteredMorphKeyV1*);
        Alter alter = nullptr;
        MmsResult queryStatus = MMS_OK, copyStatus = MMS_OK;
        unsigned queries = 0, copies = 0;
        bool omit = false;
        static MmsResult MMS_CALL Sample(void* context, MmsMorphKeySetV1* view,
                                         MmsRegisteredMorphKeyV1* rows, uint32_t capacity) {
            auto& reader = *static_cast<Reader*>(static_cast<legacy_test::ModelMarks*>(context));
            if (rows) ++reader.copies;
            else ++reader.queries;
            if (capacity != (rows ? 4u : 0u)) return MMS_E_ARGUMENT;
            if (auto r = ReadMorphKeys(context, view, reader.omit ? nullptr : rows, reader.omit ? 0 : capacity))
                return r;
            if (reader.alter) reader.alter(*view, rows);
            return rows ? reader.copyStatus : reader.queryStatus;
        }
    } reader{{*state, 23}};
    plugins::LegacyMemoryCapacities caps;
    caps.models[4].morphs = std::size(keys);
    caps.models[4].morphIdentity = 37;
    caps = reader.Bind(caps);
    caps.models[4].morphs = 0;
    caps.models[4].morphIdentity = 0;
    caps.readMorphKeys = Reader::Sample;
    plugins::LegacySceneMemory saved(*state, caps, 11, 23, true);
    const auto* copy = static_cast<const mdl::ModelRecord*>(saved.Root().modelSlots[4]);
    Check(reader.queries == 1 && reader.copies == 1 && copy && copy->morphKeys && copy->morphs &&
          RangeBytes(saved.Descriptor(), copy->morphKeys) == 6 * sizeof(mdl::MorphKey) &&
          copy->morphKeys[5].value == .625f && copy->morphKeys[3].value == 1.25f &&
          copy->morphs[1].value == .375f && saved.Root().currentFrame == -7,
          "read four registered morph keys and separate local weights on a negative frame");

    unsigned rejected = 0;
    const auto reject = [&](const char* why, Reader::Alter alter = nullptr) {
        reader.alter = alter;
        try { plugins::LegacySceneMemory candidate(*state, caps, 11, 23, true); }
        catch (const std::runtime_error&) { ++rejected; return; }
        throw std::runtime_error(why);
    };
    caps.readMorphKeys = nullptr;
    reject("missing morph key service used the host pool");
    caps.readMorphKeys = Reader::Sample;
    reader.queryStatus = MMS_E_NOT_READY;
    reject("accepted a failed morph key query");
    reader.queryStatus = MMS_OK;
    reader.copyStatus = MMS_E_STALE;
    reject("accepted a failed morph key copy");
    reader.copyStatus = MMS_OK;
    reader.omit = true;
    reject("accepted a successful morph key read with missing rows");
    reader.omit = false;
    reject("accepted a short morph key header", [](auto& v, auto*) { --v.h.size; });
    reject("accepted another morph key contract", [](auto& v, auto*) { ++v.h.minor; });
    reject("accepted another morph key object", [](auto& v, auto*) { ++v.object.id.hi; });
    reject("accepted a stale morph key owner", [](auto& v, auto*) { ++v.object.generation; });
    reject("accepted a different model slot", [](auto& v, auto*) { ++v.modelSlot; });
    reject("mixed morph keys and pose projects", [](auto& v, auto*) { ++v.projectEpoch; });
    reject("accepted a stale morph key revision", [](auto& v, auto*) { --v.sceneRevision; });
    reject("accepted another morph key playhead", [](auto& v, auto*) { ++v.frame; });
    reject("accepted a different morph count", [](auto& v, auto*) { ++v.morphCount; });
    reject("accepted a missing morph pool generation", [](auto& v, auto*) { v.poolGeneration = 0; });
    reject("mixed registered morph keys and local weights from different pools",
           [](auto& v, auto*) { ++v.poolGeneration; });
    reject("accepted morph pool replacement between reads", [](auto& v, auto* r) { if (r) ++v.poolGeneration; });
    reject("accepted morph pool growth between reads", [](auto& v, auto* r) { if (r) ++v.capacity; });
    reject("accepted a short morph key copy", [](auto& v, auto* r) { if (r) --v.keyCount; });
    reject("accepted an undersized morph pool", [](auto& v, auto*) { v.capacity = v.slotCount - 1; });
    reject("accepted an inflated morph slot count", [](auto& v, auto*) { ++v.slotCount; });
    reject("accepted a missing morph root", [](auto&, auto* r) { if (r) r[2].slot = 2; });
    reject("accepted a foreign morph track", [](auto&, auto* r) { if (r) r[1].morphIndex = 1; });
    reject("two morph tracks claimed a single slot", [](auto&, auto* r) {
        if (r) r[2].next = r[3].slot = 5;
    });
    // [0, 5, 1, 1] retains four rows and the same highest slot, but a
    // second visit to root 1 must not overwrite its first, cyclic link.
    reject("accepted a duplicate morph root", [](auto&, auto* r) {
        if (!r) return;
        r[2].next = 1;
        r[3] = r[2];
        r[3].next = 0;
    });
    reject("accepted an out-of-bounds morph link", [](auto& v, auto* r) { if (r) r[0].next = v.slotCount; });
    reject("accepted a broken morph predecessor", [](auto&, auto* r) { if (r) r[1].previous = 1; });
    reject("accepted non-increasing morph frames", [](auto&, auto* r) { if (r) r[1].frame = 0; });
    reject("accepted a cyclic morph chain", [](auto&, auto* r) { if (r) r[3].next = 3; });
    reject("accepted a reserved morph byte", [](auto&, auto* r) { if (r) r[1].reserved[2] = 1; });
    reject("accepted an invalid morph weight", [](auto&, auto* r) {
        if (r) r[1].weight = std::numeric_limits<float>::quiet_NaN();
    });
    Check(copy->morphKeys[5].value == .625f && keys[5].value == .625f &&
          copy->morphKeys[1].next == 3 && keys[1].next == 3 && weights[1].value == .375f,
          "a rejected morph capture changed live data or a previous snapshot");
    std::cout << "PASS registered morph pool identity, revisions, sparse chains and "
              << rejected << " rejected captures\n";
}
