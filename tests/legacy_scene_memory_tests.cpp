#include "legacy_scene_memory.hpp"
#include "legacy_bone_key_projection.hpp"
#include "legacy_display_key_projection.hpp"
#include "legacy_model_marks_fixture.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include <cstring>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace mikumikustudio;
void Check(bool valid, const char* reason) { if (!valid) throw std::runtime_error(reason); }

static size_t RangeBytes(const MmsLegacyMemorySnapshotV1& info, const void* pointer) {
    const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(info.ranges);
    for (uint32_t i = 0; i < info.rangeCount; ++i)
        if (ranges[i].address == reinterpret_cast<uint64_t>(pointer)) return ranges[i].byteSize;
    return 0;
}

#include "legacy_registered_morph_checks.inc"
#include "legacy_track_state_checks.inc"
#include "legacy_display_state_checks.inc"

static void CheckModelFileFields() {
    static constexpr wchar_t path[256] = L"D:\\\u7d20\u6750\\\u30e2\u30c7\u30eb.pmd";
    static constexpr wchar_t directory[256] = L"D:\\\u7d20\u6750\\";
    char entries[10][100] = {"toon01.bmp", "\x83\x65.bmp"};
    std::memset(entries[9], 'z', sizeof(entries[9])); // No NUL in the last slot.
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    state->modelSlots[3] = model.get();
    std::memcpy(model->path, path, sizeof(path));
    std::memcpy(model->modelDirectory, directory, sizeof(directory));
    std::memcpy(model->pmdToonFileNames, entries, sizeof(entries));
    const auto checkFields = [&](const mdl::ModelRecord& value) {
        Check(!std::memcmp(value.path, path, sizeof(path)), "model path data");
        Check(!std::memcmp(value.modelDirectory, directory, sizeof(directory)), "model directory data");
        Check(!std::memcmp(value.pmdToonFileNames, entries, sizeof(entries)), "model toon name data");
    };
    using plugins::LegacyMmdVersion;
    state->playbackPhysicsMode = 3;
    for (auto version : {LegacyMmdVersion::V926, LegacyMmdVersion::V932}) {
        for (bool geometry : {false, true}) {
            plugins::LegacySceneMemory frozen(*state, legacy_test::ModelMarks{*state, 1}.Bind(),
                                              1, 1, geometry, nullptr, false, nullptr, {version});
            const auto* snapshot = static_cast<const mdl::ModelRecord*>(frozen.Root().modelSlots[3]);
            Check(frozen.Root().playbackPhysicsMode == (version == LegacyMmdVersion::V932 ? 3 : 0),
                  "only the verified layout receives the playback mode");
            Check(snapshot && snapshot != model.get(), "private model slot in snapshot");
            Check(snapshot->selectedBone == -1 && !snapshot->boneSelection && !snapshot->bonePhysicsState,
                  "a bone-free model has no active index, bitmap or edit flags");
            checkFields(*snapshot);
            plugins::LegacySceneMemoryView view;
            view.Refresh(frozen.CloneDetached());
            auto* root = static_cast<MMDAppState*>(view.Root());
            auto* copy = static_cast<mdl::ModelRecord*>(root->modelSlots[3]);
            Check(copy && copy != snapshot && !view.HasChanges(), "clean detached model");
            checkFields(*copy);
            copy->path[0] = L'X';
            copy->modelDirectory[0] = L'Y';
            copy->pmdToonFileNames[9][99] = '!';
            Check(view.HasChanges(), "private file edits not detected");
            checkFields(*model);
            checkFields(*snapshot);
            view.DiscardChanges();
            Check(!view.HasChanges(), "file edits remain after discard");
            checkFields(*copy);
        }
    }
}

static void CheckModelMarkValidation() {
    auto state = std::make_unique<MMDAppState>();
    auto active = std::make_unique<mdl::ModelRecord>();
    auto inactive = std::make_unique<mdl::ModelRecord>();
    state->currentFrame = -7;
    state->playbackPhysicsMode = 3;
    state->slotIdx = 1;
    state->modelSlots[1] = active.get();
    state->modelSlots[5] = inactive.get();
    mdl::BoneRecord bones[2]{};
    bones[0].hasRigidBody = 0x41;
    bones[0].physicsDisabled = 1;
    bones[1].hasRigidBody = 1;
    bones[1].gap0.b[0] = 0xA5;
    bones[1].tailIdx = 47;
    mdl::BoneKey keys[7]{};
    keys[0].next = 4;
    keys[4].frame = 6;
    keys[4].position[2] = -2.f;
    unsigned char marks[2]{};
    inactive->boneCount = 2;
    inactive->boneTable = bones;
    inactive->boneKeys = keys;
    inactive->boneSelection = marks;
    inactive->selectedBone = -1;
    struct Reader {
        legacy_test::ModelMarks source;
        void (*alter)(MmsModelMarksV1&) = nullptr;
        void (*alterEdits)(MmsBoneEditsV1&) = nullptr;
        void (*alterPose)(MmsLocalPoseViewV1&, MmsLocalBonePoseV1*) = nullptr;
        void (*alterKeys)(MmsBoneKeySetV1&, MmsRegisteredBoneKeyV1*) = nullptr;
        MmsResult queryStatus = MMS_OK, copyStatus = MMS_OK;
        bool omitKeys = false;
        MmsResult poseStatus = MMS_OK;
        bool omitRows = false;
        bool shortRead = false;
        bool shortEdits = false;
        unsigned calls = 0, poseCalls = 0, keyQueries = 0, keyCopies = 0;
    } reader{{*state, 23}};
    plugins::LegacyMemoryCapacities caps;
    caps.models[5].bones = std::size(keys);
    caps.models[5].boneIdentity = 19;
    caps = reader.source.Bind(caps);
    // Only the service knows the pool's extent and generation.
    caps.models[5].bones = 0;
    caps.models[5].boneIdentity = 0;
    caps.marksContext = &reader;
    caps.readDisplayKeys = [](void* context, MmsDisplayKeySetV1* out,
                              MmsRegisteredDisplayKeyV1* rows, uint32_t count, uint8_t* ik, uint32_t ikCapacity,
                              MmsDisplayParentV1* parents, uint32_t parentCapacity) -> MmsResult {
        return legacy_test::ModelMarks::ReadDisplayKeys(&static_cast<Reader*>(context)->source, out, rows, count,
                                                       ik, ikCapacity, parents, parentCapacity);
    };
    caps.readTrackStates = [](void* context, MmsPoseTrackViewV1* out, MmsPoseTrackStateV1* rows,
                              uint32_t count) -> MmsResult {
        return legacy_test::ModelMarks::ReadTrackStates(&static_cast<Reader*>(context)->source, out, rows, count);
    };
    caps.readModelMarks = [](void* context, MmsModelMarksV1* out, uint8_t* bytes, uint32_t capacity) -> MmsResult {
        auto& r = *static_cast<Reader*>(context);
        ++r.calls;
        if (r.shortRead && capacity) --capacity;
        const auto result = legacy_test::ModelMarks::Read(&r.source, out, bytes, capacity);
        if (result || out->modelSlot != 5) return result;
        out->focusedBone = 1; // Last focus persists after clearing the editable set.
        if (r.alter) r.alter(*out);
        return MMS_OK;
    };
    caps.readBoneEdits = [](void* context, MmsBoneEditsV1* out, uint8_t* bytes, uint32_t capacity) -> MmsResult {
        auto& r = *static_cast<Reader*>(context);
        if (r.shortEdits && capacity) --capacity;
        const auto result = legacy_test::ModelMarks::ReadEdits(&r.source, out, bytes, capacity);
        if (!result && out->modelSlot == 5 && r.alterEdits) r.alterEdits(*out);
        return result;
    };
    caps.readLocalBones = [](void* context, MmsLocalPoseViewV1* out, MmsLocalBonePoseV1* rows,
                             uint32_t count) -> MmsResult {
        auto& r = *static_cast<Reader*>(context);
        ++r.poseCalls;
        if (!count && rows) return MMS_E_ARGUMENT;
        const auto result = legacy_test::ModelMarks::ReadLocalBones(
            &r.source, out, r.omitRows ? nullptr : rows, r.omitRows ? 0 : count);
        if (result || (out->modelSlot != 5 && out->modelSlot != UINT32_MAX)) return result;
        if (r.alterPose) r.alterPose(*out, rows);
        return r.poseStatus;
    };
    caps.readBoneKeys = [](void* context, MmsBoneKeySetV1* out, MmsRegisteredBoneKeyV1* rows,
                           uint32_t capacity) -> MmsResult {
        auto& r = *static_cast<Reader*>(context);
        const auto result = legacy_test::ModelMarks::ReadBoneKeys(
            &r.source, out, r.omitKeys ? nullptr : rows, r.omitKeys ? 0 : capacity);
        if (result || out->modelSlot != 5) return result;
        if (rows) {
            ++r.keyCopies;
            if (capacity != out->keyCount) return MMS_E_ARGUMENT;
        } else ++r.keyQueries;
        if (r.alterKeys) r.alterKeys(*out, rows);
        return rows ? r.copyStatus : r.queryStatus;
    };
    plugins::LegacySceneMemory frozen(*state, caps, 11, 23);
    const auto* saved = static_cast<const mdl::ModelRecord*>(frozen.Root().modelSlots[5]);
    Check(reader.calls == 2 && reader.poseCalls == 2 && saved && saved->selectedBone == 1 && saved->boneSelection &&
          saved->boneSelection != marks && !saved->boneSelection[0] && !saved->boneSelection[1],
          "read each model once and preserve inactive focus without inventing a selected bone");
    Check(!saved->bonePhysicsState, "missing edit array became an all-zero edit array");
    Check(reader.keyQueries == 1 && reader.keyCopies == 1 && saved->boneKeys &&
          RangeBytes(frozen.Descriptor(), saved->boneKeys) == 5 * sizeof(mdl::BoneKey) &&
          saved->boneKeys[0].next == 4 && !saved->boneKeys[4].previous && saved->boneKeys[4].position[2] == -2.f,
          "query once and copy three reachable keys spanning five slots of a seven-slot pool");
    Check(saved->boneTable[1].tailIdx == 47 && !saved->boneTable[1].gap0.b[0],
          "typed bone metadata must exclude native padding");
    unsigned char edits[2]{};
    inactive->bonePhysicsState = edits;
    plugins::LegacySceneMemory zero(*state, caps, 11, 23);
    const auto* clean = static_cast<const mdl::ModelRecord*>(zero.Root().modelSlots[5]);
    Check(clean && clean->bonePhysicsState && clean->bonePhysicsState != edits &&
          clean->bonePhysicsState != clean->boneSelection && !clean->bonePhysicsState[0] && !clean->bonePhysicsState[1] &&
          RangeBytes(zero.Descriptor(), clean->bonePhysicsState) == sizeof(edits),
          "all-zero edit array must have independent storage and its exact range");
    marks[0] = 0x41;
    edits[1] = 0x81;
    const auto rejectCapture = [&](const char* why) {
        try { plugins::LegacySceneMemory candidate(*state, caps, 11, 23); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error(why);
    };
    const auto rejectKeys = [&](const char* why, void (*alter)(MmsBoneKeySetV1&, MmsRegisteredBoneKeyV1*)) {
        reader.alterKeys = alter;
        rejectCapture(why);
        reader.alterKeys = nullptr;
    };
    const auto keyService = caps.readBoneKeys;
    caps.readBoneKeys = nullptr;
    rejectCapture("missing key service used the private host pool");
    caps.readBoneKeys = keyService;
    reader.queryStatus = MMS_E_NOT_READY;
    rejectCapture("accepted a failed key query");
    reader.queryStatus = MMS_OK;
    reader.copyStatus = MMS_E_STALE;
    rejectCapture("accepted key rows returned alongside an error");
    reader.copyStatus = MMS_OK;
    reader.omitKeys = true;
    rejectCapture("accepted a successful key read with missing rows");
    reader.omitKeys = false;
    rejectKeys("accepted an old key header", [](auto& v, auto*) { --v.h.size; });
    rejectKeys("accepted another key contract", [](auto& v, auto*) { ++v.h.minor; });
    rejectKeys("accepted keys for another object", [](auto& v, auto*) { ++v.object.id.lo; });
    rejectKeys("accepted a stale key owner", [](auto& v, auto*) { ++v.object.generation; });
    rejectKeys("accepted a different key slot", [](auto& v, auto*) { ++v.modelSlot; });
    rejectKeys("mixed key and pose projects", [](auto& v, auto*) { ++v.projectEpoch; });
    rejectKeys("accepted an old key revision", [](auto& v, auto*) { --v.sceneRevision; });
    rejectKeys("accepted a different key frame", [](auto& v, auto*) { ++v.frame; });
    rejectKeys("accepted a different bone count", [](auto& v, auto*) { --v.boneCount; });
    rejectKeys("accepted keys without a pool generation", [](auto& v, auto*) { v.poolGeneration = 0; });
    rejectKeys("accepted a pool replacement between reads", [](auto& v, auto* rows) { if (rows) ++v.poolGeneration; });
    rejectKeys("accepted pool growth between reads", [](auto& v, auto* rows) { if (rows) ++v.capacity; });
    rejectKeys("accepted a short key copy", [](auto& v, auto* rows) { if (rows) --v.keyCount; });
    rejectKeys("accepted a slot count exceeding pool capacity", [](auto& v, auto*) { v.capacity = v.slotCount - 1; });
    rejectKeys("accepted an inflated used range", [](auto& v, auto*) { ++v.slotCount; });
    rejectKeys("accepted a missing root", [](auto&, auto* rows) { if (rows) rows[2].slot = 2; });
    rejectKeys("accepted a foreign bone", [](auto&, auto* rows) { if (rows) rows[1].boneIndex = 1; });
    rejectKeys("accepted a duplicate slot", [](auto&, auto* rows) { if (rows) rows[1].slot = 0; });
    rejectKeys("accepted a broken successor", [](auto&, auto* rows) { if (rows) rows[0].next = 3; });
    rejectKeys("accepted a broken predecessor", [](auto&, auto* rows) { if (rows) rows[1].previous = 1; });
    rejectKeys("accepted a non-increasing key frame", [](auto&, auto* rows) { if (rows) rows[1].frame = 0; });
    rejectKeys("accepted an unterminated final chain", [](auto&, auto* rows) { if (rows) rows[2].next = 4; });
    rejectKeys("accepted a reserved key byte", [](auto&, auto* rows) { if (rows) rows[1].reserved[1] = 1; });
    Check(saved->boneKeys[4].position[2] == -2.f && keys[4].position[2] == -2.f && keys[0].next == 4,
          "rejected key copies changed a published snapshot or the source");
    const auto reject = [&](const char* why, void (*alter)(MmsModelMarksV1&) = nullptr) {
        reader.alter = alter;
        rejectCapture(why);
        reader.alter = nullptr;
    };
    const auto service = caps.readModelMarks;
    caps.readModelMarks = nullptr;
    reject("missing model reader used a host fallback");
    caps.readModelMarks = service;
    reader.shortRead = true;
    reject("accepted a short inactive bone bitmap");
    reader.shortRead = false;
    reject("accepted an old marks header", [](auto& m) { --m.h.size; });
    reject("accepted the wrong model identity", [](auto& m) { ++m.object.id.hi; });
    reject("accepted the wrong model generation", [](auto& m) { ++m.object.generation; });
    reject("accepted the wrong model slot", [](auto& m) { m.modelSlot = 1; });
    reject("accepted a missing epoch", [](auto& m) { m.projectEpoch = 0; });
    reject("mixed two project epochs", [](auto& m) { ++m.projectEpoch; });
    reject("accepted an old scene revision", [](auto& m) { --m.sceneRevision; });
    reject("accepted a truncated successful bitmap", [](auto& m) { --m.boneCount; });
    reject("accepted a foreign morph table", [](auto& m) { ++m.morphCount; });
    // The incomplete fixture would also fail later when copying its null
    // morph pool. A mismatched service count must be detected before that.
    const auto callsBeforeMismatch = reader.calls;
    inactive->morphCount = 1;
    reject("accepted a short service morph table", [](auto& m) { m.morphCount = 0; });
    inactive->morphCount = 0;
    Check(reader.calls == callsBeforeMismatch + 2 && saved->boneCount == 2 && !saved->morphCount,
          "validate member counts before model traversal and retain the previous isolated snapshot");
    std::puts("PASS service member counts before legacy table traversal");
    reject("accepted an invalid focus", [](auto& m) { m.focusedBone = 2; });
    reject("accepted a different active bone", [](auto& m) { m.activeBone = 0; });
    reject("truncated a display mark", [](auto& m) { m.displayMark = 256; });
    const auto rejectEdits = [&](const char* why, void (*alter)(MmsBoneEditsV1&)) {
        reader.alterEdits = alter;
        rejectCapture(why);
        reader.alterEdits = nullptr;
    };
    const auto editService = caps.readBoneEdits;
    caps.readBoneEdits = nullptr;
    rejectCapture("missing edit reader used a host fallback");
    caps.readBoneEdits = editService;
    reader.shortEdits = true;
    rejectCapture("accepted a short edit array");
    reader.shortEdits = false;
    rejectEdits("accepted an old edit header", [](auto& e) { --e.h.size; });
    rejectEdits("accepted another edit contract", [](auto& e) { ++e.h.minor; });
    rejectEdits("accepted edits for another model", [](auto& e) { ++e.object.id.lo; });
    rejectEdits("accepted edits for a stale generation", [](auto& e) { ++e.object.generation; });
    rejectEdits("accepted edits for a different slot", [](auto& e) { e.modelSlot = 1; });
    rejectEdits("accepted edits without an epoch", [](auto& e) { e.projectEpoch = 0; });
    rejectEdits("mixed mark and edit epochs", [](auto& e) { ++e.projectEpoch; });
    rejectEdits("accepted an old edit revision", [](auto& e) { --e.sceneRevision; });
    rejectEdits("accepted a partial edit array", [](auto& e) { --e.boneCount; });
    rejectEdits("accepted an adjacent signed frame", [](auto& e) { ++e.frame; });
    rejectEdits("accepted a non-boolean availability", [](auto& e) { e.available = 2; });
    const auto rejectPose = [&](const char* why, void (*alter)(MmsLocalPoseViewV1&, MmsLocalBonePoseV1*)) {
        reader.alterPose = alter;
        rejectCapture(why);
        reader.alterPose = nullptr;
    };
    const auto poseService = caps.readLocalBones;
    caps.readLocalBones = nullptr;
    rejectCapture("missing pose reader used a native fallback");
    caps.readLocalBones = poseService;
    reader.poseStatus = MMS_E_STALE;
    rejectCapture("accepted output after a failed pose read");
    reader.poseStatus = MMS_OK;
    reader.omitRows = true;
    rejectCapture("accepted success with unwritten pose rows");
    reader.omitRows = false;
    rejectPose("accepted a truncated pose header", [](auto& v, auto*) { --v.h.size; });
    rejectPose("accepted another pose contract", [](auto& v, auto*) { ++v.h.major; });
    rejectPose("accepted a pose revision fallback", [](auto& v, auto*) { ++v.h.minor; });
    rejectPose("accepted a different pose owner", [](auto& v, auto*) { ++v.object.id.hi; });
    rejectPose("accepted a stale pose generation", [](auto& v, auto*) { ++v.object.generation; });
    rejectPose("accepted a different pose slot", [](auto& v, auto*) { --v.modelSlot; });
    rejectPose("mixed marks and poses across projects", [](auto& v, auto*) { ++v.projectEpoch; });
    rejectPose("accepted a stale pose revision", [](auto& v, auto*) { --v.sceneRevision; });
    rejectPose("accepted a different pose frame", [](auto& v, auto*) { ++v.frame; });
    rejectPose("accepted a short pose table", [](auto& v, auto*) { --v.boneCount; });
    rejectPose("accepted reserved pose header bits", [](auto& v, auto*) { v.reserved = 1; });
    rejectPose("combined two internally consistent but different physics modes", [](auto& v, auto* rows) {
        v.physicsMode = 2;
        rows[0].flags = 0;
    });
    rejectPose("accepted unknown pose flags", [](auto& v, auto*) { v.flags |= 2; });
    rejectPose("accepted missing pose edit flags", [](auto& v, auto*) { v.flags = 0; });
    rejectPose("accepted a reserved pose byte", [](auto&, auto* rows) { rows[1].reserved = 1; });
    rejectPose("accepted unknown readout flags", [](auto&, auto* rows) { rows[0].flags |= 2; });
    rejectPose("ignored physics readout on an unedited rigid bone", [](auto&, auto* rows) { rows[0].flags = 0; });
    rejectPose("accepted physics readout on an edited bone",
               [](auto&, auto* rows) { rows[1].flags = MMS_POSE_READOUT_PHYSICS; });
    rejectPose("accepted physics readout without a rigid body", [](auto&, auto* rows) { rows[0].hasRigidBody = 0; });
    rejectPose("lost the raw edit byte", [](auto&, auto* rows) { rows[1].edited = 1; });
    state->playbackPhysicsMode = 2;
    rejectPose("accepted physics readout outside mode 3",
               [](auto&, auto* rows) { rows[0].flags = MMS_POSE_READOUT_PHYSICS; });
    state->playbackPhysicsMode = 3;
    inactive->bonePhysicsState = nullptr;
    rejectPose("invented pose edit flags", [](auto& v, auto*) { v.flags = MMS_POSE_HAS_EDITS; });
    inactive->bonePhysicsState = edits;
    plugins::LegacySceneMemoryView owner;
    owner.Refresh(std::make_unique<plugins::LegacySceneMemory>(*state, caps, 11, 23));
    const auto current = [&] { return owner.BoneSourceCurrent(5, *inactive, 19); };
    Check(current(), "nonzero native padding invalidated a typed pose");
    bones[1].rotQuat[2] = .25f;
    Check(!current(), "changed quaternion retained write authority");
    bones[1].rotQuat[2] = 0;
    bones[1].physicsDisabled = 1;
    Check(!current(), "changed physics flag retained write authority");
    bones[1].physicsDisabled = 0;
    for (unsigned component : {0u, 6u}) {
        bones[1].ikBackup[component] = .5f;
        Check(!current(), "changed pose backup retained write authority");
        bones[1].ikBackup[component] = 0.f;
        Check(current(), "restored pose backup still invalidated the source");
    }
    bones[1].tailIdx = 48;
    Check(!current(), "changed metadata retained write authority");
    bones[1].tailIdx = 47;
    reader.alterPose = [](auto&, auto* rows) { rows[1].translation[1] = -2.f; };
    owner.Refresh(std::make_unique<plugins::LegacySceneMemory>(*state, caps, 11, 23));
    Check(!current(), "a projected pose different from live authoring cannot authorize a write");
    reader.alterPose = nullptr;
    Check(!saved->bonePhysicsState && !clean->bonePhysicsState[1] && edits[1] == 0x81,
          "rejected edit captures changed the live array or a previous snapshot");
    Check(!saved->boneSelection[0] && saved->selectedBone == 1 && marks[0] == 0x41 && inactive->selectedBone == -1,
          "rejected mark captures changed the live model or a previous snapshot");

    // Without any model, the context-only pose query still supplies the root mode.
    state->modelSlots[1] = state->modelSlots[5] = nullptr;
    state->slotIdx = 0;
    reader.calls = reader.poseCalls = 0;
    reader.alterPose = [](auto& v, auto*) { v.physicsMode = 2; };
    plugins::LegacySceneMemory empty(*state, caps, 11, 23);
    Check(!reader.calls && reader.poseCalls == 1 && empty.Root().currentFrame == -7 &&
          empty.Root().playbackPhysicsMode == 2 && state->playbackPhysicsMode == 3,
          "empty scene must use one context-only read and keep the host mode unchanged");
    rejectPose("accepted a model in an empty pose context", [](auto& v, auto*) { v.object.id.lo = 1; });
    rejectPose("accepted a model slot in an empty pose context", [](auto& v, auto*) { v.modelSlot = 0; });
    rejectPose("accepted a context without a project", [](auto& v, auto*) { v.projectEpoch = 0; });
    rejectPose("accepted a stale context revision", [](auto& v, auto*) { ++v.sceneRevision; });
    rejectPose("accepted the wrong context frame", [](auto& v, auto*) { ++v.frame; });
    rejectPose("accepted bones in an empty pose context", [](auto& v, auto*) { v.boneCount = 1; });
    rejectPose("accepted edit flags in an empty pose context", [](auto& v, auto*) { v.flags = MMS_POSE_HAS_EDITS; });
    rejectPose("accepted reserved context bits", [](auto& v, auto*) { v.reserved = 1; });
    reader.poseStatus = MMS_E_NOT_READY;
    rejectCapture("unavailable pose context used a host fallback");
    Check(empty.Root().playbackPhysicsMode == 2, "failed context capture changed a published physics mode");
}

static void CheckRegisteredPoolLifetime() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    state->modelSlots[4] = model.get();
    mdl::BoneRecord bone{};
    mdl::MorphRecord morph{};
    mdl::BoneKey bones[512]{};
    mdl::MorphKey morphs[512]{};
    model->boneCount = model->morphCount = 1;
    model->boneTable = &bone; model->morphs = &morph;
    model->boneKeys = bones; model->morphKeys = morphs;
    bones[0].position[0] = 1.f; morphs[0].value = .25f;
    plugins::LegacyMemoryCapacities caps;
    auto& pools = caps.models[4];
    pools = {2, 2, 0, 17, 23};
    legacy_test::ModelMarks reader{*state, 1};
    const auto snapshot = [&] {
        return std::make_unique<plugins::LegacySceneMemory>(*state, reader.Bind(caps), 7, reader.revision, true);
    };
    plugins::LegacySceneMemoryView view(true);
    auto initial = snapshot();
    auto old = initial->CloneDetached();
    view.Refresh(initial->CloneDetached());
    initial.reset();
    auto* root = static_cast<MMDAppState*>(view.Root());
    const auto current = [&] { return static_cast<mdl::ModelRecord*>(root->modelSlots[4]); };
    const auto extent = [&](size_t count) {
        return RangeBytes(view.Descriptor(), current()->boneKeys) == count * sizeof(mdl::BoneKey) &&
               RangeBytes(view.Descriptor(), current()->morphKeys) == count * sizeof(mdl::MorphKey);
    };
    auto* owner = current();
    auto* b = owner->boneKeys;
    auto* m = owner->morphKeys;
    const auto clean = view.CaptureEdits();
    Check(extent(2) && b != bones && m != morphs && view.IsCurrent(clean), "initial private pool ranges");

    // The second pool exceeds the commit budget. Only its head is reachable.
    ++reader.revision;
    pools.bones = std::size(bones);
    pools.morphs = (size_t(1) << 30) / sizeof(mdl::MorphKey) + 1;
    bones[0].next = 450; bones[450].frame = 12;
    morphs[0].value = .5f;
    auto oversized = snapshot();
    bool rejected = false;
    try { view.Refresh(std::move(oversized)); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected && view.IsCurrent(clean) && view.Descriptor().sceneRevision == 1 &&
          current() == owner && owner->boneKeys == b && owner->morphKeys == m &&
          extent(2) && !b[0].next && m[0].value == .25f, "failed growth changed the previous publication");

    pools.morphs = std::size(morphs);
    morphs[0].next = 451; morphs[451] = {15, 0, 0, .75f, 1};
    bones[511].frame = 77; morphs[511].value = .125f; // Unreachable source bytes.
    const auto publish = [&] { view.Refresh(snapshot()->CloneDetached()); };
    publish();
    Check(view.Root() == root && current() == owner && owner->boneKeys == b && owner->morphKeys == m &&
          extent(512) && !view.IsCurrent(clean) && b[0].next == 450 && b[450].frame == 12 &&
          m[0].next == 451 && m[451].value == .75f && !b[511].frame && !m[511].value,
          "detached growth moved private pools or exposed unused source slots");
    b[511].frame = 99; m[511].value = 1.f;
    const auto dirty = view.CaptureEdits();
    Check(view.HasChanges(true) && dirty.Blocks().size() == 2 && view.IsCurrent(dirty) &&
          bones[511].frame == 77 && morphs[511].value == .125f, "grown tails escaped private edit detection");
    view.DiscardChanges();
    Check(!view.HasChanges() && !view.IsCurrent(dirty) && !b[511].frame && !m[511].value,
          "discard left edits in newly committed pages");

    ++reader.revision;
    bones[0].next = morphs[0].next = 0;
    pools.bones = pools.morphs = 3;
    publish();
    Check(current() == owner && owner->boneKeys != b && owner->morphKeys != m && extent(3),
          "shrinking pools retained obsolete ranges");
    b = owner->boneKeys; m = owner->morphKeys;
    ++reader.revision; ++pools.boneIdentity;
    publish();
    Check(current() == owner && owner->boneKeys != b && owner->morphKeys == m, "isolated bone pool replacement");
    b = owner->boneKeys;
    ++reader.revision; ++pools.morphIdentity;
    publish();
    Check(current() == owner && owner->boneKeys == b && owner->morphKeys != m, "isolated morph pool replacement");
    m = owner->morphKeys;
    ++reader.revision;
    reader.identity = [](const void*) { return MmsObjectRef{{5, 1}, 2}; };
    publish();
    Check(view.Root() == root && current() != owner && current()->boneKeys != b && current()->morphKeys != m &&
          extent(3) && current()->morphKeys[0].value == .5f, "same-address model replacement reused private storage");
    const auto* frozen = static_cast<const mdl::ModelRecord*>(old->Root().modelSlots[4]);
    Check(old->Descriptor().sceneRevision == 1 && !frozen->boneKeys[0].next && frozen->morphKeys[0].value == .25f,
          "old detached snapshot changed after live growth and replacement");
    std::cout << "PASS detached bone and morph pool growth, rollback, shrink and generation changes\n";
}

static void CheckDetachedWorkerView() {
    constexpr size_t capacity = 128;
    std::unique_ptr<plugins::LegacySceneMemory> detached;
    plugins::LegacySceneMemoryView worker;
    {
        auto live = std::make_unique<MMDAppState>();
        auto keys = std::make_unique<mdl::CameraKey[]>(capacity);
        auto object = std::make_unique<mdl::AccessoryRecord>();
        D3DMATERIAL9 material{};
        material.Diffuse.r = .75f;
        object->materialCount = 1; object->materials = &material;
        live->objectSlots[2] = object.get(); live->axisMeshObject = object.get();
        live->currentFrame = 14; live->cameraKeyTrack = keys.get();
        keys[0].distance = -45.f;
        keys[capacity - 1].distance = 90.f; // Unreachable source slot.
        plugins::LegacyMemoryCapacities caps;
        caps.camera = capacity;
        plugins::LegacySceneMemory frozen(*live, caps, 19, 23);
        detached = frozen.CloneDetached();
        const auto& info = detached->Descriptor();
        Check(info.sceneGeneration == 19 && info.sceneRevision == 23 && detached->Root().currentFrame == 14,
              "detached frame and revisions");
        Check(info.ranges != frozen.Descriptor().ranges && info.rootPointerAddress != frozen.Descriptor().rootPointerAddress &&
              *reinterpret_cast<MMDAppState* const*>(info.rootPointerAddress) == &detached->Root(),
              "detached descriptor points into the source snapshot");
        const auto* copy = static_cast<const mdl::AccessoryRecord*>(detached->Root().objectSlots[2]);
        const auto* original = static_cast<const mdl::AccessoryRecord*>(frozen.Root().objectSlots[2]);
        Check(copy && copy != original && detached->Root().axisMeshObject == copy &&
              RangeBytes(info, copy) == sizeof(*copy) && RangeBytes(info, copy->materials) == sizeof(material) &&
              copy->materials != original->materials, "detached alias or nested allocation still belongs to source");
        Check(RangeBytes(info, detached->Root().cameraKeyTrack) == sizeof(mdl::CameraKey) &&
              detached->Root().cameraKeyTrack != frozen.Root().cameraKeyTrack, "detached compact key baseline");
        worker.Refresh(frozen.CloneDetached());
        auto* root = static_cast<MMDAppState*>(worker.Root());
        auto* pool = static_cast<mdl::CameraKey*>(root->cameraKeyTrack);
        Check(RangeBytes(worker.Descriptor(), pool) == capacity * sizeof(*pool) &&
              pool[capacity - 1].distance == 0.f, "worker projection lost the complete zeroed key pool");
        SYSTEM_INFO system{}; GetSystemInfo(&system);
        const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(worker.Descriptor().ranges);
        size_t budget = frozen.Bytes();
        for (uint32_t i = 0; i < worker.Descriptor().rangeCount; ++i)
            budget += (ranges[i].byteSize + system.dwPageSize - 1) / system.dwPageSize * system.dwPageSize;
        Check(frozen.WorkerViewBytes() == budget, "worker estimate omitted page-rounded projection capacity");
        pool[0].distance = -12.f; pool[capacity - 1].distance = 10.f;
        Check(worker.HasChanges() && keys[0].distance == -45.f && keys[capacity - 1].distance == 90.f &&
              static_cast<const mdl::CameraKey*>(frozen.Root().cameraKeyTrack)[0].distance == -45.f,
              "worker writes changed the live pool or frozen baseline");
        worker.DiscardChanges();
        Check(!worker.HasChanges() && pool[0].distance == -45.f && pool[capacity - 1].distance == 0.f,
              "worker failed to restore its private baseline and spare slot");
        material.Diffuse.r = 0.f; keys[0].distance = 1.f; live->currentFrame = 0;
    }
    const auto* object = static_cast<const mdl::AccessoryRecord*>(detached->Root().objectSlots[2]);
    Check(object && detached->Root().axisMeshObject == object &&
          static_cast<const D3DMATERIAL9*>(object->materials)->Diffuse.r == .75f &&
          static_cast<const mdl::CameraKey*>(detached->Root().cameraKeyTrack)[0].distance == -45.f &&
          detached->Root().currentFrame == 14, "detached graph expired with its snapshot or live scene");
    auto* previousRoot = static_cast<MMDAppState*>(worker.Root());
    const auto* previousKeys = previousRoot->cameraKeyTrack;
    worker.Refresh(std::move(detached));
    Check(worker.Root() == previousRoot && previousRoot->cameraKeyTrack == previousKeys,
          "refresh from same frozen snapshot moved cached worker addresses");
}

static void CheckDetachedWorkerBudget() {
    auto state = std::make_unique<MMDAppState>();
    mdl::CameraKey head{};
    state->cameraKeyTrack = &head;
    plugins::LegacyMemoryCapacities caps;
    // Only the head is reachable. No oversized pool is allocated by this fixture.
    const size_t oversized[] = {size_t(1024) * 1024 * 1024 / sizeof(head) + 1, SIZE_MAX / sizeof(head)};
    for (const auto capacity : oversized) {
        caps.camera = capacity;
        plugins::LegacySceneMemory frozen(*state, caps, 1, 1);
        Check(RangeBytes(frozen.Descriptor(), frozen.Root().cameraKeyTrack) == sizeof(head), "oversized baseline copied unused slots");
        bool estimateRejected = false, cloneRejected = false;
        try { (void)frozen.WorkerViewBytes(); } catch (const std::runtime_error&) { estimateRejected = true; }
        try { (void)frozen.CloneDetached(); } catch (const std::runtime_error&) { cloneRejected = true; }
        Check(estimateRejected && cloneRejected, "worker accepted a declared pool exceeding its allocation budgets");
    }
}

static void CheckNativeEditorFlagsProjection() {
    // Audited MMDMainData destinations from refs/mmd_plugin.h. Keep these
    // independent of the production Facade mapping and MMS source layout.
    static constexpr size_t offsets[]{0x13E8, 0x9FA72, 0x9FCA0, 0x9FCA1, 0x9FCA2,
        0xA10F8, 0xA1104, 0xA1105, 0xA1106, 0xA1107, 0xA1154};
    auto state = std::make_unique<MMDAppState>();
    state->groundShadowEnabled = state->characterTransparentMode = state->followCameraEnabled =
        state->playbackStartsAtCurrentFrame = state->projectedShadowBlendEnabled = state->selfShadowEnabled =
        state->blackBackgroundEnabled = state->modelNonDisplayMode = state->wavPlaysOnFrameMove =
        state->floorVisible = state->wireframeRenderingEnabled = 1;
    state->cameraPosX = 12.5f; state->cameraPosY = -3.f; state->cameraPosZ = 7.25f;
    state->cameraPitch = .25f; state->cameraYaw = -.5f; state->cameraRoll = .75f;
    state->cameraDistance = -57.125f; state->cameraFov = 48;
    state->currentFrame = 37; state->timelineStartFrame = 9;
    std::vector<unsigned char> sourceBefore(sizeof(*state));
    std::memcpy(sourceBefore.data(), state.get(), sourceBefore.size());
    plugins::LegacyMemoryCapacities caps;
    const plugins::LegacySceneMemory::EditorFlagsProjector zero = [](void* destination, uint64_t bytes) -> MmsResult {
        if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
        auto* output = static_cast<unsigned char*>(destination);
        for (const auto offset : offsets) output[offset] = 0;
        return MMS_OK;
    };
    const plugins::LegacySceneMemory::EditorFlagsProjector alternating = [](void* destination, uint64_t bytes) -> MmsResult {
        if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
        auto* output = static_cast<unsigned char*>(destination);
        for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) output[offsets[i]] = i % 2;
        return MMS_OK;
    };
    const plugins::LegacySceneMemory::EditorFlagsProjector unavailable = [](void* destination, uint64_t bytes) -> MmsResult {
        if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
        static_cast<unsigned char*>(destination)[offsets[0]] = 0;
        return MMS_E_NOT_READY;
    };
    const auto checkUnrelatedFields = [&](const plugins::LegacySceneMemory& snapshot) {
        const auto* output = reinterpret_cast<const unsigned char*>(&snapshot.Root());
        const auto scalar = [&](size_t offset, float expected) {
            float actual = 0;
            std::memcpy(&actual, output + offset, sizeof(actual));
            Check(actual == expected, "native flags projection changed an unrelated camera scalar");
        };
        scalar(0x36C, 12.5f); scalar(0x370, -3.f); scalar(0x374, 7.25f);
        scalar(0x348, .25f); scalar(0x34C, -.5f); scalar(0x350, .75f);
        scalar(0xA1900, -57.125f); scalar(0x9F0B4, 48.f);
        Check(snapshot.Root().currentFrame == 37 && snapshot.Root().timelineStartFrame == 9,
              "native flags projection changed unrelated frame or camera fields");
        Check(snapshot.Descriptor().sceneGeneration == 19 && snapshot.Descriptor().sceneRevision == 23,
              "native flags projection changed snapshot identity");
    };
    const auto pointerSource = [](void*, MmsUiPointerStateV1* out) -> MmsResult {
        out->xPx = -95;
        return MMS_OK;
    };
    caps.readPointerState = pointerSource;
    bool missingRates = false;
    try { plugins::LegacySceneMemory invalid(*state, caps, 19, 23, false, nullptr, false, zero); }
    catch (const std::runtime_error&) { missingRates = true; }
    Check(missingRates, "missing native curve service cannot fall back to raw editor fields");
    caps.readRateState = [](void*, MmsUiCurveRateStateV1* out) -> MmsResult {
        out->controls = {20, 20, 107, 107};
        out->clipboard[0].x1 = 255;
        return MMS_OK;
    };
    caps.readPointerState = nullptr;
    bool missingPointer = false;
    try { plugins::LegacySceneMemory invalid(*state, caps, 19, 23, false, nullptr, false, zero); }
    catch (const std::runtime_error&) { missingPointer = true; }
    Check(missingPointer, "missing pointer service cannot fall back to raw editor fields");
    caps.readPointerState = pointerSource;
    caps.mirrors.mainModule = GetModuleHandleW(nullptr);
    plugins::LegacySceneMemory dark(*state, caps, 19, 23, false, nullptr, false, zero);
    const auto* darkBytes = reinterpret_cast<const unsigned char*>(&dark.Root());
    HINSTANCE module = nullptr;
    std::memcpy(&module, darkBytes, sizeof(module));
    Check(module && module == caps.mirrors.mainModule, "legacy main module handle");
    int32_t projectedX = 0;
    std::memcpy(&projectedX, darkBytes + 0x008, sizeof(projectedX));
    Check(projectedX == -95, "pointer service publishes signed coordinates");
    for (const auto offset : offsets)
        Check(darkBytes[offset] == 0, "native zero flags were replaced by enabled source-layout fields");
    checkUnrelatedFields(dark);
    plugins::LegacySceneMemory patterned(*state, caps, 19, 23, false, nullptr, false, alternating);
    const auto* patternedBytes = reinterpret_cast<const unsigned char*>(&patterned.Root());
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i)
        Check(patternedBytes[offsets[i]] == i % 2, "native flags did not reach their reference byte destinations");
    checkUnrelatedFields(patterned);

    std::unique_ptr<plugins::LegacySceneMemory> rejected;
    bool refused = false;
    try { rejected = std::make_unique<plugins::LegacySceneMemory>(*state, caps, 19, 23, false, nullptr, false, unavailable); }
    catch (const std::runtime_error&) { refused = true; }
    Check(refused && !rejected, "failed native flags projection published a source-layout fallback");
    for (const auto offset : offsets)
        Check(darkBytes[offset] == 0, "failed candidate changed an already published snapshot");
    Check(!std::memcmp(sourceBefore.data(), state.get(), sourceBefore.size()),
          "native flags projection modified source authoring state");
    std::cout << "native editor flags: source isolation, reference destinations and failed capture rejection passed\n";
}

int main() {
    try {
        CheckModelFileFields();
        CheckModelMarkValidation();
        CheckRegisteredMorphKeys();
        CheckPlaybackTracks();
        CheckRegisteredDisplayKeys();
        CheckRegisteredPoolLifetime();
        CheckDetachedWorkerView();
        CheckDetachedWorkerBudget();
        CheckNativeEditorFlagsProjection();
        auto state = std::make_unique<MMDAppState>();
        mdl::CameraKey camera[4]{};
        mdl::LightKey light[2]{};
        mdl::SelfShadowKey shadow[3]{};
        mdl::GravityKey gravity[2]{};
        mdl::AccessoryKey accessory[3]{};
        camera[0].next = 3; camera[3].frame = 30;
        camera[3].distance = -57.1f; camera[3].eye[1] = 14.27f;
        camera[3].target[0] = .23f; camera[3].perspective = 1;
        camera[3].parentModel = -1; camera[3].interpolation[3][5] = 107;
        light[0].next = 1; light[1].frame = 10;
        light[1].direction[2] = -.75f; light[1].color[0] = .8f;
        shadow[0].next = 2; shadow[2].frame = 20;
        shadow[2].mode = 2; shadow[2].distance = .01f;
        std::memset(shadow[2].reserved0, 0xCD, sizeof(shadow[2].reserved0));
        gravity[0].next = 1; gravity[1].frame = 1;
        gravity[1].acceleration = 9.8f; gravity[1].direction[1] = -1;
        gravity[1].noise = 17; gravity[1].noiseEnabled = 1;
        accessory[0].next = 2; accessory[2].frame = 2;
        accessory[2].parentModel = 7; accessory[2].parentBone = 1;
        accessory[2].position[0] = 3; accessory[2].rotation[2] = .5f;
        accessory[2].scale = 2; accessory[2].opacity = .7f;
        state->cameraKeyTrack = camera; state->lightKeyTrack = light;
        state->selfShadowKeyTrack = shadow; state->gravityKeyTrack = gravity;
        state->accKeyTracks[9] = accessory;
        auto model = std::make_unique<mdl::ModelRecord>();
        mdl::BoneRecord bones[2]{};
        mdl::BoneKey keys[5]{};
        mdl::DisplayKey display[2]{};
        unsigned char selected[2]{0, 1}, edited[2]{1, 0}, ik[1]{1};
        mdl::BoneReference parents[1]{{-1, -1}};
        std::memcpy(bones[1].name, "center", 7);
        bones[1].trans[0] = 99.f; // Evaluated pose must not replace authored keys.
        model->boneTable = bones;
        model->boneCount = 2;
        model->boneKeys = keys;
        model->morphCount = 1;
        // The native model has no key pool. Only the service supplies it.
        model->ikChainCount = 1;
        model->displayKeys = display;
        model->boneOrderCount = 1;
        model->boneSelection = selected;
        model->bonePhysicsState = edited;
        model->selectedBone = 1;
        // The host's chain ends at the root. Only the key service links slot 4.
        keys[4].position[0] = -8.f;
        display[0].ikStates = ik;
        display[0].selectorStates = parents;
        state->modelSlots[7] = model.get();
        state->slotIdx = 7;
        state->currentFrame = 30;
        state->playbackPhysicsMode = 2;
        plugins::LegacyMemoryCapacities caps;
        caps.camera = 4; caps.light = 2; caps.shadow = 3; caps.gravity = 2;
        caps.accessories[9] = 3;
        caps.models[7] = {5, 11, 2};
        // Deliberately disagree with the native pose, key values, selection and edits.
        auto markState = std::make_unique<MMDAppState>();
        auto markModel = std::make_unique<mdl::ModelRecord>();
        mdl::BoneKey registered[5]{};
        registered[0].allocated = 0x81;
        registered[0].physicsDisabled = 0x41;
        registered[1].next = 4;
        registered[3].frame = 99; // Unreachable storage must not leak into a gap.
        registered[4].frame = 30;
        registered[4].previous = 1;
        registered[4].position[0] = 3.5f;
        registered[4].position[1] = -0.f;
        registered[4].rotation[2] = -.75f;
        registered[4].rotation[3] = -.5f;
        registered[4].allocated = 1;
        registered[4].physicsDisabled = 1;
        registered[4].interpolation[9] = 87;
        registered[4].reserved[1] = 0xCD;
        mdl::MorphKey registeredMorphs[11]{};
        registeredMorphs[0] = {0, 0, 6, -0.f, 0x41};
        registeredMorphs[5] = {9, 0, 0, -8.f, 1}; // Unreachable, inside the used extent.
        registeredMorphs[6] = {4, 0, 7, -.25f, 0};
        registeredMorphs[7] = {12, 6, 8, .625f, 0x81};
        registeredMorphs[7].reserved[0] = 0xCD;
        registeredMorphs[8] = {19, 7, 0, 1.5f, 0};
        registeredMorphs[10] = {31, 0, 0, 9.f, 1}; // Unreachable, outside the used extent.
        mdl::BoneRecord authored[2]{};
        authored[0].trans[2] = -3.75f;
        authored[1].trans[0] = 7.25f;
        authored[1].trans[1] = -0.f;
        authored[1].rotQuat[0] = .25f;
        authored[1].rotQuat[2] = -.5f;
        authored[1].rotQuat[3] = 1.5f;
        authored[1].hasRigidBody = 0x41;
        authored[1].physicsDisabled = 1;
        authored[0].hasRigidBody = 1;
        authored[0].physicsDisabled = 1;
        const float backups[2][7]{
            {14.f, -.75f, -0.f, -.5f, .5f, .5f, -.5f},
            {-13.5f, 2.5f, .125f, .25f, -.25f, -.375f, .625f}
        };
        std::memcpy(authored[0].ikBackup, backups[0], sizeof(backups[0]));
        std::memcpy(authored[1].ikBackup, backups[1], sizeof(backups[1]));
        unsigned char marks[2]{0x41, 1}, editFlags[2]{0, 0x41};
        markState->currentFrame = state->currentFrame;
        markState->playbackPhysicsMode = 3;
        markState->modelSlots[7] = markModel.get();
        markModel->boneCount = 2;
        markModel->boneTable = authored;
        markModel->boneKeys = registered;
        markModel->morphCount = model->morphCount;
        markModel->morphKeys = registeredMorphs;
        markModel->displayKeys = display;
        markModel->ikChainCount = markModel->boneOrderCount = 1;
        markModel->boneSelection = marks;
        markModel->bonePhysicsState = editFlags;
        markModel->selectedBone = 0;
        markModel->displayKeyframesPresent = 0x80;
        markModel->selectedMorphs[1] = -1;
        markModel->selectedMorphs[3] = -1;
        plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*markState, 23}.Bind(caps), 11, 23);
        auto* copy = static_cast<const mdl::ModelRecord*>(snapshot.Root().modelSlots[7]);
        const auto* cameraCopy = static_cast<const mdl::CameraKey*>(snapshot.Root().cameraKeyTrack);
        const auto* lightCopy = static_cast<const mdl::LightKey*>(snapshot.Root().lightKeyTrack);
        const auto* shadowCopy = static_cast<const mdl::SelfShadowKey*>(snapshot.Root().selfShadowKeyTrack);
        const auto* gravityCopy = static_cast<const mdl::GravityKey*>(snapshot.Root().gravityKeyTrack);
        const auto* accessoryCopy = static_cast<const mdl::AccessoryKey*>(snapshot.Root().accKeyTracks[9]);
        Check(cameraCopy != camera && !std::memcmp(&cameraCopy[3], &camera[3], sizeof(camera[3])), "camera key fields");
        Check(lightCopy != light && !std::memcmp(&lightCopy[1], &light[1], sizeof(light[1])), "light key fields");
        Check(gravityCopy != gravity && !std::memcmp(&gravityCopy[1], &gravity[1], sizeof(gravity[1])), "gravity key fields");
        Check(accessoryCopy != accessory && !std::memcmp(&accessoryCopy[2], &accessory[2], sizeof(accessory[2])), "accessory key fields");
        int legacyShadowMode = -1;
        std::memcpy(&legacyShadowMode, &shadowCopy[2].mode, sizeof(legacyShadowMode));
        Check(shadowCopy != shadow && legacyShadowMode == 2 && shadowCopy[2].distance == .01f, "32-bit legacy shadow mode");
        Check(shadow[2].reserved0[0] == 0xCD, "shadow padding conversion must not mutate the host");
        Check(copy && copy != model.get(), "model isolation");
        const auto* sampled = copy->morphKeys;
        Check(!model->morphKeys && sampled && sampled != registeredMorphs &&
              RangeBytes(snapshot.Descriptor(), sampled) == 9 * sizeof(*sampled) &&
              !std::memcmp(&sampled[0].value, &registeredMorphs[0].value, sizeof(float)) &&
              sampled[0].allocated == 0x41 && sampled[0].next == 6 && !sampled[5].frame && !sampled[5].allocated &&
              !sampled[6].previous && sampled[6].next == 7 && sampled[6].value == -.25f &&
              sampled[7].frame == 12 && sampled[7].previous == 6 && sampled[7].next == 8 &&
              sampled[7].value == .625f && sampled[7].allocated == 0x81 && !sampled[7].reserved[0] &&
              sampled[8].previous == 7 && sampled[8].value == 1.5f && !sampled[8].next,
              "sparse registered morph keys must come from the service, preserving raw values and selection");
        Check(copy->boneTable != bones && copy->boneKeys && copy->boneKeys != keys && copy->boneKeys != registered &&
              RangeBytes(snapshot.Descriptor(), copy->boneKeys) == sizeof(registered), "array isolation and key extent");
        Check(copy->boneKeys[0].allocated == 0x81 && copy->boneKeys[0].physicsDisabled == 0x41 &&
              copy->boneKeys[1].next == 4 && !copy->boneKeys[3].frame && !copy->keyVisitMap[3] &&
              copy->keyVisitMap[4] == 1 && copy->boneKeys[4].previous == 1 && copy->boneKeys[4].frame == 30 &&
              !std::memcmp(copy->boneKeys[4].position, registered[4].position, sizeof(registered[4].position)) &&
              !std::memcmp(copy->boneKeys[4].rotation, registered[4].rotation, sizeof(registered[4].rotation)) &&
              !copy->boneKeys[4].reserved[1] && !keys[1].next && keys[4].position[0] == -8.f && !keys[4].allocated,
              "registered key projection reads the service, preserves raw values and excludes unused slots and padding");
        Check(copy->boneSelection != selected && copy->boneSelection[1] == 1, "selection isolation");
        Check(copy->boneSelection != marks && copy->boneSelection[0] == 0x41 && copy->selectedBone == 0 &&
              copy->displayKeyframesPresent == 0x80 &&
              !std::memcmp(copy->selectedMorphs, markModel->selectedMorphs, sizeof(copy->selectedMorphs)) &&
              RangeBytes(snapshot.Descriptor(), copy->boneSelection) == sizeof(marks),
              "editor marks and panel indices must come from the supplied model reader");
        Check(copy->bonePhysicsState && copy->bonePhysicsState != copy->boneSelection &&
              copy->bonePhysicsState != editFlags && copy->bonePhysicsState != edited &&
              !std::memcmp(copy->bonePhysicsState, editFlags, sizeof(editFlags)) &&
              RangeBytes(snapshot.Descriptor(), copy->bonePhysicsState) == sizeof(editFlags) &&
              edited[0] == 1 && edited[1] == 0,
              "the independent edit reader must supply exact bytes without changing the host");
        Check(model->selectedBone == 1 && !selected[0] && !model->displayKeyframesPresent && !model->selectedMorphs[1],
              "mark projection changed native model fields");
        const auto& pose = copy->boneTable[1];
        Check(copy->boneKeys[4].position[0] == 3.5f && bones[1].trans[0] == 99.f &&
              copy->boneTable != authored && RangeBytes(snapshot.Descriptor(), copy->boneTable) == sizeof(bones) &&
              copy->boneTable[0].trans[2] == -3.75f && !std::memcmp(pose.name, bones[1].name, sizeof(pose.name)) &&
              !std::memcmp(pose.trans, authored[1].trans, sizeof(pose.trans)) &&
              !std::memcmp(pose.rotQuat, authored[1].rotQuat, sizeof(pose.rotQuat)) &&
              pose.hasRigidBody == 0x41 && pose.physicsDisabled == 1 &&
              !bones[1].hasRigidBody && !bones[1].physicsDisabled && !bones[1].rotQuat[3],
              "the pose service must preserve raw displacement, quaternion and physics independently of keys");
        Check(snapshot.Root().playbackPhysicsMode == 3 && state->playbackPhysicsMode == 2 &&
              !std::memcmp(copy->boneTable[0].ikBackup, backups[0], sizeof(backups[0])) &&
              !std::memcmp(pose.ikBackup, backups[1], sizeof(backups[1])) &&
              !bones[0].ikBackup[0] && !bones[1].ikBackup[6],
              "the pose service must supply the root mode and both active and inactive readout backups");
        Check(copy->boneKeys[4].allocated == 1 && copy->boneKeys[4].physicsDisabled == 1, "selection / physics bytes");
        Check(copy->boneKeys[4].interpolation[9] == 87, "interpolation preservation");
        Check(copy->displayKeys[0].ikStates != ik && *copy->displayKeys[0].ikStates == 1, "IK pointer isolation");
        Check(copy->displayKeys[0].selectorStates != parents && copy->displayKeys[0].selectorStates[0].modelIndex == -1, "parent pointer isolation");
        Check(!copy->vertexBuffer && !copy->scenePtr, "unsupported pointers cleared");
        const auto& info = snapshot.Descriptor();
        Check(info.magic == MMS_LEGACY_MEMORY_MAGIC && info.sceneGeneration == 11 && info.sceneRevision == 23, "descriptor identity");
        Check(*reinterpret_cast<const MMDAppState* const*>(info.rootPointerAddress) == &snapshot.Root(), "legacy anchor");
        registered[4] = {};
        std::memset(registeredMorphs, 0, sizeof(registeredMorphs));
        keys[4].position[0] = 15.f; selected[1] = 0; ik[0] = 0;
        camera[3].distance = 0; light[1].color[0] = 0;
        gravity[1].noise = 0; accessory[2].scale = 0; shadow[2].mode = 0;
        marks[0] = marks[1] = 0;
        editFlags[1] = 0;
        authored[0] = {};
        authored[1] = {};
        bones[1].trans[0] = -1;
        markModel.reset(); markState.reset();
        model.reset(); state.reset();
        Check(copy->boneSelection[0] == 0x41 && copy->selectedMorphs[3] == -1 && copy->bonePhysicsState[1] == 0x41,
              "model marks and edit flags survive reader retirement");
        std::exception_ptr error;
        std::thread workerThread([&] {
            try {
                plugins::LegacySceneMemoryView worker;
                worker.Refresh(snapshot.CloneDetached());
                auto* workerRoot = static_cast<MMDAppState*>(worker.Root());
                auto* workerModel = static_cast<mdl::ModelRecord*>(workerRoot->modelSlots[7]);
                Check(workerModel->bonePhysicsState && workerModel->bonePhysicsState != copy->bonePhysicsState &&
                      workerModel->bonePhysicsState != workerModel->boneSelection && workerModel->bonePhysicsState[1] == 0x41 &&
                      !worker.HasChanges(), "worker did not receive an isolated copy of the edit bytes");
                Check(workerModel->boneKeys && workerModel->boneKeys != copy->boneKeys &&
                      workerModel->boneKeys[4].position[0] == 3.5f && workerModel->boneKeys[4].rotation[2] == -.75f,
                      "worker registered keys depend on the retired reader");
                workerModel->boneKeys[4].position[0] = 18.f;
                Check(worker.HasChanges() && copy->boneKeys[4].position[0] == 3.5f,
                      "a private key edit changed the published snapshot");
                worker.DiscardChanges();
                Check(!worker.HasChanges() && workerModel->boneKeys[4].position[0] == 3.5f,
                      "discard failed to restore the registered key");
                auto* morphs = workerModel->morphKeys;
                Check(morphs && morphs != sampled && RangeBytes(worker.Descriptor(), morphs) == sizeof(registeredMorphs) &&
                      morphs[7].frame == 12 && morphs[7].value == .625f && morphs[7].allocated == 0x81 &&
                      !morphs[5].value && !morphs[10].frame && !morphs[10].allocated,
                      "worker lost registered morphs or exposed unreachable keys after service retirement");
                morphs[7].value = -1.f;
                morphs[10].frame = 32;
                Check(worker.HasChanges() && sampled[7].value == .625f,
                      "private morph changes escaped the worker");
                worker.DiscardChanges();
                Check(!worker.HasChanges() && morphs[7].value == .625f && !morphs[10].frame,
                      "discard failed to restore the morph pool and its tail");
                auto& local = workerModel->boneTable[1];
                Check(&local != &pose && local.trans[0] == 7.25f && local.rotQuat[3] == 1.5f &&
                      local.hasRigidBody == 0x41 && local.physicsDisabled == 1,
                      "detached pose depends on a retired host or service");
                Check(workerRoot->playbackPhysicsMode == 3 &&
                      !std::memcmp(workerModel->boneTable[0].ikBackup, backups[0], sizeof(backups[0])) &&
                      !std::memcmp(local.ikBackup, backups[1], sizeof(backups[1])),
                      "detached worker lost the sampled physics mode or backups");
                workerRoot->playbackPhysicsMode = 1;
                local.ikBackup[6] = 0;
                Check(worker.HasChanges() && snapshot.Root().playbackPhysicsMode == 3 && pose.ikBackup[6] == backups[1][6],
                      "worker physics writes changed the original snapshot");
                worker.DiscardChanges();
                Check(!worker.HasChanges() && workerRoot->playbackPhysicsMode == 3 && local.ikBackup[6] == backups[1][6],
                      "discard failed to restore worker physics data");
                workerModel->bonePhysicsState[1] = 1;
                Check(worker.HasChanges() && copy->bonePhysicsState[1] == 0x41 && workerModel->boneSelection[1] == 1,
                      "private edit flags were not tracked independently");
                worker.DiscardChanges();
                Check(!worker.HasChanges() && workerModel->bonePhysicsState[1] == 0x41,
                      "discard failed to restore non-boolean edit bytes");
                local.trans[0] = 25.f;
                Check(worker.HasChanges() && pose.trans[0] == 7.25f, "private pose write escaped the worker");
                worker.DiscardChanges();
                Check(!worker.HasChanges() && local.trans[0] == 7.25f, "discard failed to restore local authoring");
            } catch (...) { error = std::current_exception(); }
        });
        workerThread.join();
        if (error) std::rethrow_exception(error);
        Check(copy->boneKeys[4].position[0] == 3.5f && copy->boneSelection[1] && *copy->displayKeys[0].ikStates, "snapshot survives source retirement");
        Check(cameraCopy[3].distance == -57.1f && lightCopy[1].color[0] == .8f &&
              gravityCopy[1].noise == 17 && accessoryCopy[2].scale == 2 && shadowCopy[2].mode == 2,
              "global keys survive source edits and retirement");

        auto invalid = std::make_unique<MMDAppState>();
        auto invalidModel = std::make_unique<mdl::ModelRecord>();
        invalidModel->boneCount = 2; invalidModel->boneTable = bones; invalidModel->boneKeys = keys;
        invalid->modelSlots[7] = invalidModel.get();
        keys[1].next = 4;
        keys[4].previous = 1;
        keys[4].frame = 30;
        for (auto next : {4u, 5u}) {
            keys[4].next = next; // Cycle, then one-past-allocation.
            bool rejected = false;
            try { plugins::LegacySceneMemory bad(*invalid, legacy_test::ModelMarks{*invalid, 1}.Bind(caps), 1, 1); }
            catch (const std::runtime_error&) { rejected = true; }
            Check(rejected, "invalid key chain rejected");
        }
        std::cout << "legacy memory: isolation, source retirement, authored keys, selection, bounds and corrupt chains passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
