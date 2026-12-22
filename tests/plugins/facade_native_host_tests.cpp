// Integrate the Facade's native factory with the real manager and scene store.
// Linking native_scene.cpp into this EXE deliberately makes the existing EXE
// module the plugin: no extra Facade copy or discovery manifest is involved.
#include "../../src/plugins/manager.hpp"
#include "../../src/legacy_adapter/native_scene.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;
namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

constexpr char identity[] = "org.mikumikustudio.facade";
constexpr std::uint64_t allFlags = (UINT64_C(1) << 11) - 1;
constexpr std::size_t extent = 0xA1155, guard = 16;
constexpr unsigned char sentinel = 0xC7;
struct ExpectedFlag { std::uint64_t bit; std::size_t offset; };
// Independent reference offsets, not the production projection lookup table.
constexpr std::array<ExpectedFlag, 11> expected{{
    {MMS_SCENE_EDITOR_GROUND_SHADOW, 0x13E8},
    {MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY, 0x9FA72},
    {MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING, 0x9FCA0},
    {MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME, 0x9FCA1},
    {MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY, 0x9FCA2},
    {MMS_SCENE_EDITOR_SELF_SHADOW, 0xA10F8},
    {MMS_SCENE_EDITOR_BLACK_BACKGROUND, 0xA1104},
    {MMS_SCENE_EDITOR_CHARACTER_HIDDEN, 0xA1105},
    {MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE, 0xA1106},
    {MMS_SCENE_EDITOR_FLOOR_VISIBLE, 0xA1107},
    {MMS_SCENE_EDITOR_WIREFRAME, 0xA1154},
}};

struct Image {
    std::vector<unsigned char> bytes = std::vector<unsigned char>(extent + 2 * guard, sentinel);
    void* Data() { return bytes.data() + guard; }
    void Check(std::uint64_t enabled) const {
        auto wanted = std::vector<unsigned char>(bytes.size(), sentinel);
        for (const auto& field : expected) wanted[guard + field.offset] = (enabled & field.bit) ? 1 : 0;
        CHECK(bytes == wanted);
    }
};

struct Fixture {
    fs::path root;
    unsigned reads = 0, captures = 0;
    std::uint64_t enabled = 0, known = allFlags;
    MmsResult readResult = MMS_OK;
    std::function<void()> duringRead;
    std::vector<std::string> logs;
    std::shared_ptr<plugins::SceneStore> scene;

    explicit Fixture(fs::path path) : root(std::move(path)) {
        CHECK(fs::create_directories(root / "plugins"));
        scene = std::make_shared<plugins::SceneStore>(
            [this](const MmsSceneQueryV1&, std::shared_ptr<const plugins::SceneData>&) {
                ++captures;
                return MMS_E_UNSUPPORTED;
            }, std::function<bool(MmsId)>{}, plugins::SceneStore::TextureCapture{},
            [this](MmsSceneEditorFlagsV1& flags) {
                ++reads;
                if (duringRead) duringRead();
                flags = {plugins::Header<MmsSceneEditorFlagsV1>(), known, enabled};
                return readResult;
            });
    }
    std::unique_ptr<plugins::Manager> Open() {
        auto manager = std::make_unique<plugins::Manager>(root / "data",
            [this](const std::string& message) { logs.push_back(message); },
            std::function<void()>{}, false, scene);
        manager->Load(root / "plugins");
        CHECK(manager->Status().empty());
        return manager;
    }
    void Project(std::uint64_t value) {
        enabled = value;
        const auto before = reads;
        Image image;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
        image.Check(value);
        CHECK(reads == before + 1);
        CHECK(captures == 0);
    }
};

void NoVisibleTestWindow() {
    unsigned visible = 0;
    CHECK(EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM context) -> BOOL {
        if (IsWindowVisible(window)) ++*reinterpret_cast<unsigned*>(context);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&visible)) != FALSE);
    CHECK(visible == 0);
}

plugins::PluginStatus Status(const plugins::Manager& manager, const std::string& id) {
    const auto all = manager.Status();
    const auto found = std::find_if(all.begin(), all.end(), [&](const auto& status) { return status.id == id; });
    CHECK(found != all.end());
    return *found;
}

void BindingAndRetirement(const fs::path& root, HMODULE executable) {
    Fixture fixture(root);
    {
        auto manager = fixture.Open();
        NoVisibleTestWindow();
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
        CHECK(fixture.reads == 0 && fixture.captures == 0);
        CHECK(Status(*manager, identity).stage == "started");
        CHECK(manager->Status().size() == 1);
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
        CHECK(manager->Status().size() == 1);
        CHECK(fixture.reads == 0 && fixture.captures == 0);

        fixture.Project(0);
        fixture.Project(allFlags);
        for (const auto& field : expected) fixture.Project(field.bit);
        fixture.Project(MMS_SCENE_EDITOR_SELF_SHADOW | MMS_SCENE_EDITOR_FLOOR_VISIBLE |
            MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY | (UINT64_C(1) << 61));

        for (std::uint64_t generation : {UINT64_C(2), UINT64_C(9)}) {
            MmsCodeEventV1 reset{plugins::Header<MmsCodeEventV1>(), static_cast<std::uint32_t>(generation), 0};
            manager->Event(MMS_EVENT_SCENE_RESET, {&reset, sizeof(reset)}, 1,
                {{UINT64_C(0x1234), UINT64_C(0x5678)}, generation});
            fixture.Project(generation & allFlags);
            CHECK(Status(*manager, identity).stage == "started");
        }

        const auto before = fixture.reads;
        Image refused;
        const auto original = refused.bytes;
        fixture.known &= ~MMS_SCENE_EDITOR_WIREFRAME;
        CHECK(MMSFacadeProjectEditorFlags(refused.Data(), extent) == MMS_E_UNSUPPORTED);
        CHECK(refused.bytes == original);
        fixture.known = allFlags;
        fixture.readResult = MMS_E_STALE;
        CHECK(MMSFacadeProjectEditorFlags(refused.Data(), extent) == MMS_E_STALE);
        CHECK(refused.bytes == original);
        fixture.readResult = MMS_OK;
        CHECK(fixture.reads == before + 2 && fixture.captures == 0);
        fixture.Project(MMS_SCENE_EDITOR_BLACK_BACKGROUND);

        for (const std::string id : {"", "Bad.Uppercase", "invalid id", "org/example"})
            CHECK(manager->AttachInternalPlugin(executable, id) == MMS_E_ARGUMENT);
        CHECK(manager->AttachInternalPlugin(nullptr, "org.example.null") == MMS_E_ARGUMENT);
        const auto foreign = GetModuleHandleW(L"kernel32.dll");
        CHECK(foreign && foreign != executable);
        CHECK(manager->AttachInternalPlugin(foreign, identity) == MMS_E_CONFLICT);
        CHECK(manager->AttachInternalPlugin(foreign, "org.example.foreign") == MMS_E_NOT_FOUND);

        const auto preThreadReads = fixture.reads;
        MmsResult attachResult = MMS_OK, projectionResult = MMS_OK;
        std::thread worker([&] {
            attachResult = manager->AttachInternalPlugin(executable, identity);
            projectionResult = MMSFacadeProjectEditorFlags(refused.Data(), extent);
        });
        worker.join();
        CHECK(attachResult == MMS_E_THREAD && projectionResult == MMS_E_THREAD);
        CHECK(fixture.reads == preThreadReads && fixture.captures == 0);
        CHECK(refused.bytes == original);

        // A second valid identity still cannot manufacture a second singleton.
        // Failed-create retirement must not stop the first native client.
        CHECK(manager->AttachInternalPlugin(executable, "org.example.duplicate") == MMS_E_CONFLICT);
        CHECK(Status(*manager, "org.example.duplicate").stage == "failed");
        CHECK(Status(*manager, identity).stage == "started");
        fixture.Project(MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING);
        NoVisibleTestWindow();

        const auto lastRead = fixture.reads;
        CHECK(manager->Stop());
        CHECK(Status(*manager, identity).stage == "stopped");
        CHECK(MMSFacadeProjectEditorFlags(refused.Data(), extent) == MMS_E_NOT_READY);
        CHECK(refused.bytes == original && fixture.reads == lastRead && fixture.captures == 0);
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_E_NOT_READY);
        CHECK(manager->Stop());
        NoVisibleTestWindow();
    }
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
}

struct MarksProvider final : plugins::TimelineSelectionProvider {
    std::array<std::uint8_t, 2> marks{0x41, 0x80};
    std::array<std::uint8_t, 2> edits{0, 0x81};
    MmsResult ReadBoneEdits(MmsBoneEditsV1& sample, const std::uint8_t*& bytes) override {
        sample.modelSlot = 6;
        sample.boneCount = 2;
        sample.frame = -7;
        sample.available = 1;
        bytes = edits.data();
        return MMS_OK;
    }
    unsigned reads = 0;
    MmsResult ReadMarks(MmsModelMarksV1& sample, const std::uint8_t*& bytes) override {
        ++reads;
        sample.modelSlot = 6;
        sample.boneCount = 2;
        sample.activeBone = sample.focusedBone = 1;
        sample.displayMark = 0x81;
        sample.morphCount = 3;
        sample.morphPanel[2] = 2;
        bytes = marks.data();
        return MMS_OK;
    }
    MmsResult Read(MmsTimelineSelectionV1&, const std::vector<MmsSelectionKeyV1>*&) override {
        return MMS_E_UNSUPPORTED;
    }
    MmsResult Prepare(const MmsTimelineSelectionV1&, std::uint32_t, const std::vector<MmsSelectionKeyV1>&,
                      const MmsUiTimelineCellV1*, std::unique_ptr<plugins::TimelineSelectionChange>&) override {
        return MMS_E_UNSUPPORTED;
    }
};

// A small shared input span can advertise too much aggregate work without
// allocating 64 MiB or handing a provider an out-of-bounds pointer.
void CheckMixedPoseBudget(const MmsPoseBatchV1& sample) {
    constexpr uint32_t modelCount = 128;
    constexpr uint32_t rows = (64u * 1024u * 1024u) / modelCount / sizeof(MmsMorphKeyDeltaV1);
    constexpr auto keyBytes = modelCount * rows * sizeof(MmsMorphKeyDeltaV1);
    static_assert(keyBytes <= 64u * 1024u * 1024u &&
                  keyBytes + 2 * modelCount * sizeof(MmsMorphWeightEditV1) > 64u * 1024u * 1024u);
    std::vector<MmsMorphKeyDeltaV1> deltas(rows);
    const MmsMorphWeightEditV1 weights[]{{1, .5f, .25f}, {2, .125f, .375f}};
    std::vector<MmsMorphKeyModelEditV1> keys(modelCount, *sample.models->morphKeys);
    std::vector<MmsPoseModelEditV1> models(modelCount, *sample.models);
    for (uint32_t n = 0; n < modelCount; ++n) {
        auto& model = models[n];
        auto& key = keys[n];
        model.modelSlot = key.expected.modelSlot = n;
        model.object.id.lo = key.expected.object.id.lo = n + 1;
        model.morphs = weights;
        model.morphEditCount = 2;
        model.morphKeys = &key;
        key.expected.capacity = key.expected.slotCount = key.expected.keyCount = key.count = rows;
        key.changes = deltas.data();
    }
    auto batch = sample;
    batch.models = models.data();
    batch.modelCount = modelCount;
    batch.morphKeyCount = modelCount * rows;
    CHECK(MMSFacadeApplyPoseBatch(&batch) == MMS_E_MEMORY);
    --batch.morphKeyCount;
    CHECK(MMSFacadeApplyPoseBatch(&batch) == MMS_E_MEMORY);
}

void CheckDisplayKeyBudget(const MmsDisplayKeyBatchV1& sample) {
    constexpr uint32_t modelCount = 128;
    constexpr uint32_t rows = (64u * 1024u * 1024u) / modelCount / sizeof(MmsDisplayKeyDeltaV1) + 1;
    std::vector<MmsDisplayKeyDeltaV1> deltas(rows);
    std::vector<MmsDisplayKeyModelEditV1> models(modelCount, *sample.models);
    for (uint32_t n = 0; n < modelCount; ++n) {
        auto& entry = models[n];
        entry.expected.modelSlot = n;
        entry.expected.object.id.lo = n + 1;
        entry.expected.capacity = entry.expected.slotCount = entry.expected.keyCount = entry.count = rows;
        entry.changes = deltas.data();
    }
    auto batch = sample;
    batch.models = models.data();
    batch.modelCount = modelCount;
    CHECK(MMSFacadeApplyDisplayKeys(&batch) == MMS_E_MEMORY);
    models.back().expected.modelSlot = modelCount - 2;
    CHECK(MMSFacadeApplyDisplayKeys(&batch) == MMS_E_ARGUMENT);
}

void ExplicitMemberAccess(const fs::path& root, HMODULE executable) {
    using Access = plugins::Manager::MemberAccess;
    Fixture fixture(root);
    // Reuse the module and identity across independent managers. The native
    // client's cached service must never carry a grant to the next owner.
    for (const auto access : {Access::None, Access::Read, Access::ReadWithLocalPose, Access::Read, Access::None}) {
        auto manager = fixture.Open();
        auto provider = std::make_unique<MarksProvider>();
        auto& source = *provider;
        manager->Ui().Input().SetSelectionProvider(std::move(provider));
        std::array<MmsLocalBonePoseV1, 2> local{{
            {{0, -0.0f, 0}, {0, 0, 0, 1}, 0, 1, 1, 0, {-4,5,6}, {0,0,0,-1}, MMS_POSE_READOUT_PHYSICS},
            {{1.25f, 0, -4}, {0, 0.25f, 0, -0.5f}, 0x81, 0, 1, 0}
        }};
        std::array<MmsRegisteredBoneKeyV1, 3> keys{{
            {0, 0, 0, 0, 4, {}, {0, 0, 0, 1}},
            {0, 4, 30, 0, 0, {1.25f, -0.0f, 3}, {0, .6f, 0, -.8f}, {96, 2, 3, 127}, 0x80, 0x41},
            {1, 1, 0, 0, 0, {-1, 2, 3}, {0, 0, 0, -1}}
        }};
        std::array<MmsRegisteredMorphKeyV1, 4> morphKeys{{
            {0, 0, 0, 0, 0, -0.0f}, {1, 1, 0, 0, 7, .125f},
            {1, 7, 12, 1, 0, .625f, 0x81}, {2, 2, 0, 0, 0, 1.25f}
        }};
        unsigned poseReads = 0, poseWrites = 0, keyReads = 0, morphKeyReads = 0, morphWrites = 0;
        unsigned trackReads = 0;
        // Only bone cursors and morph activity are present in this sample.
        std::array<MmsPoseTrackStateV1, 5> tracks{{
            {4, 0}, {UINT32_MAX, 0}, {0, 0x80}, {0, 1}, {0, 0}
        }};
        MmsMorphKeyDeltaV1 delta{};
        MmsMorphKeyModelEditV1 target{};
        MmsRegisteredDisplayKeyV1 displayRow{0,0,0,0,0x82,0x81,MMS_DISPLAY_KEY_HAS_IK | MMS_DISPLAY_KEY_HAS_PARENTS,0};
        uint8_t displayIk = 0x83;
        MmsDisplayParentV1 displayParent{-1,0};
        std::array<MmsDisplayKeyDeltaV1, 3> displayChanges{};
        MmsDisplayKeyModelEditV1 displayTarget{};
        unsigned displayWrites = 0;
        unsigned mixedWrites = 0;
        MmsMorphWeightEditV1 weight{1, 1.5f, -.5f};
        MmsPoseModelEditV1 model{};
        MmsPoseBatchV1 mixed{plugins::Header<MmsPoseBatchV1>()};
        const auto submitMixed = [&] { return MMSFacadeApplyPoseBatch(&mixed); };
        std::shared_ptr<plugins::SceneEditSourceProof> retained;
        MmsHandle submitted = 0;
        const std::array<MmsId, 2> boneIds{{{UINT64_C(0x100000009), 11}, {17, UINT64_C(0x200000023)}}};
        manager->SetLocalPoseAccess([&](MmsLocalPoseViewV1& view, MmsLocalBonePoseV1* out,
                                       uint32_t count, uint32_t first, MmsId* ids) -> MmsResult {
            ++poseReads;
            view.physicsMode = 3;
            if (!view.object.id.lo && !view.object.id.hi && !view.object.generation &&
                !count && !out && !first && !ids && view.modelSlot==UINT32_MAX) {
                view.frame = -7;
                view.sceneRevision = 42;
                return MMS_OK;
            }
            if (first || count > local.size() || view.object.id.lo != 91 || view.object.id.hi != 92 ||
                view.object.generation != 3 || (view.modelSlot != UINT32_MAX && view.modelSlot != 6)) return MMS_E_STALE;
            view.sceneRevision = 42;
            view.modelSlot = 6;
            view.boneCount = 2;
            view.frame = -7;
            view.flags = MMS_POSE_HAS_EDITS;
            if (count) std::memcpy(out, local.data(), sizeof(*out) * count);
            if (ids) std::memcpy(ids, boneIds.data(), sizeof(*ids) * count);
            return MMS_OK;
        }, [&](const MmsLocalPoseViewV1&, const MmsLocalBoneEditV1*, uint32_t) -> MmsResult {
            ++poseWrites;
            return MMS_E_UNSUPPORTED;
        }, [&](MmsBoneKeySetV1& view, MmsRegisteredBoneKeyV1* out, uint32_t capacity) -> MmsResult {
            ++keyReads;
            if (view.object.id.lo != 91 || view.object.id.hi != 92 || view.object.generation != 3 ||
                (view.modelSlot != UINT32_MAX && view.modelSlot != 6)) return MMS_E_STALE;
            view.modelSlot = 6;
            view.sceneRevision = 42;
            view.poolGeneration = UINT64_C(0x100000003);
            view.boneCount = 2;
            view.capacity = 8;
            view.keyCount = 3;
            view.slotCount = 5;
            view.frame = -7;
            // The manager must not publish its temporary header on failure.
            if (out && capacity < keys.size()) return MMS_E_MEMORY;
            if (out) std::memcpy(out, keys.data(), keys.size() * sizeof(*out));
            return MMS_OK;
        }, [](MmsLocalMorphViewV1& view, float* out, uint32_t capacity) -> MmsResult {
            if (out && capacity < 3) return MMS_E_MEMORY;
            view.modelSlot = 6; view.sceneRevision = 42; view.poolGeneration = 7;
            view.frame = -7; view.morphCount = 3;
            if (out) { out[0] = -.25f; out[1] = 1.5f; out[2] = 0; }
            return MMS_OK;
        }, [&](const MmsPoseBatchV1& batch, const std::shared_ptr<plugins::SceneEditSourceProof>& proof) -> MmsResult {
            ++mixedWrites;
            MmsSceneEditSourceV1 desc{plugins::Header<MmsSceneEditSourceV1>()};
            if (!manager->CanInvokeEdit() || !proof || proof->Query(desc) || !batch.source ||
                desc.source != batch.source || desc.kind != MMS_SCENE_EDIT_SOURCE_HOST_COMMAND ||
                !(desc.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE) || batch.modelCount != 1 || !batch.models ||
                batch.models == &model || batch.morphKeyCount != 1) return MMS_E_FAILED;
            const auto& copy = batch.models[0];
            if (!copy.morphKeys || copy.morphKeys == &target || copy.morphKeys->count != 1 ||
                !copy.morphKeys->changes || copy.morphKeys->changes == &delta ||
                copy.morphEditCount != model.morphEditCount ||
                (model.morphEditCount ? !copy.morphs || copy.morphs == &weight : copy.morphs != nullptr))
                return MMS_E_FAILED;
            // Simulate a window callback replacing caller-owned inputs before
            // the provider consumes its snapshot, including the nested header.
            const auto original = target;
            const auto originalDelta = delta;
            const auto originalWeight = weight;
            model.morphKeys = nullptr;
            target = {};
            delta = {};
            weight = {};
            const bool intact = copy.morphKeys && copy.morphKeys->changes &&
                !std::memcmp(&copy.morphKeys->expected, &original.expected, sizeof(original.expected)) &&
                !std::memcmp(copy.morphKeys->changes, &originalDelta, sizeof(originalDelta)) &&
                (!copy.morphs || !std::memcmp(copy.morphs, &originalWeight, sizeof(originalWeight)));
            weight = originalWeight;
            delta = originalDelta;
            target = original;
            model.morphKeys = &target;
            if (!intact) return MMS_E_FAILED;
            submitted = batch.source;
            retained = proof;
            return MMS_OK;
        }, {}, [&](MmsMorphKeySetV1& view, MmsRegisteredMorphKeyV1* out, uint32_t capacity) -> MmsResult {
            ++morphKeyReads;
            if (view.object.id.lo != 91 || view.object.id.hi != 92 || view.object.generation != 3 ||
                (view.modelSlot != UINT32_MAX && view.modelSlot != 6)) return MMS_E_STALE;
            view.modelSlot = 6;
            view.sceneRevision = 42;
            view.poolGeneration = 7;
            view.morphCount = 3;
            view.capacity = 16;
            view.keyCount = 4;
            view.slotCount = 8;
            view.frame = -7;
            if (out && capacity < morphKeys.size()) return MMS_E_MEMORY;
            if (out) std::memcpy(out, morphKeys.data(), morphKeys.size() * sizeof(*out));
            return MMS_OK;
        }, [&](const MmsMorphKeyBatchV1& batch, const std::shared_ptr<plugins::SceneEditSourceProof>& proof) -> MmsResult {
            ++morphWrites;
            MmsSceneEditSourceV1 desc{plugins::Header<MmsSceneEditSourceV1>()};
            if (!manager->CanInvokeEdit() || !proof || proof->Query(desc) || !batch.source ||
                desc.source != batch.source || desc.kind != MMS_SCENE_EDIT_SOURCE_HOST_COMMAND ||
                !(desc.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE) || batch.modelCount != 1 ||
                !batch.models || batch.models == &target) return MMS_E_FAILED;
            const auto& model = batch.models[0];
            if (model.count != 1 || !model.changes || model.changes == &delta ||
                std::memcmp(&model.expected, &target.expected, sizeof(target.expected))) return MMS_E_FAILED;
            const auto& change = model.changes[0];
            if (std::memcmp(&change.before, &morphKeys[2], sizeof(change.before))) return MMS_E_STALE;
            retained = proof;
            submitted = batch.source;
            morphKeys[2] = change.after;
            return MMS_OK;
        }, [&](MmsPoseTrackViewV1& view, MmsPoseTrackStateV1* out, uint32_t capacity) -> MmsResult {
            ++trackReads;
            if (view.object.id.lo != 91 || view.object.id.hi != 92 || view.object.generation != 3 ||
                (view.modelSlot != UINT32_MAX && view.modelSlot != 6)) return MMS_E_STALE;
            view.modelSlot = 6;
            view.sceneRevision = 42;
            view.bonePoolGeneration = UINT64_C(0x100000003);
            view.morphPoolGeneration = 7;
            view.displayPoolGeneration = 103;
            view.keyframeSlotCursor = 501;
            view.boneCount = 2;
            view.morphCount = 3;
            view.frame = -7;
            view.flags = MMS_POSE_HAS_BONE_CURSORS | MMS_POSE_HAS_MORPH_ACTIVE;
            if (out && capacity < tracks.size()) return MMS_E_MEMORY;
            if (out) std::memcpy(out, tracks.data(), tracks.size() * sizeof(*out));
            return MMS_OK;
        }, [&](MmsDisplayKeySetV1& view, MmsRegisteredDisplayKeyV1* rows, uint32_t capacity,
              uint8_t* ik, uint32_t ikCapacity, MmsDisplayParentV1* parents, uint32_t parentCapacity) -> MmsResult {
            if (view.object.id.lo != 91 || view.object.id.hi != 92 || view.object.generation != 3 ||
                (view.modelSlot != UINT32_MAX && view.modelSlot != 6)) return MMS_E_STALE;
            view.modelSlot = 6;
            view.sceneRevision = 42;
            view.poolGeneration = 103;
            view.frame = -7;
            view.keyCount = view.slotCount = view.ikCount = view.parentCount = 1;
            view.capacity = 4;
            if (!rows) return MMS_OK;
            if (!capacity || !ikCapacity || !parentCapacity) return MMS_E_MEMORY;
            rows[0] = displayRow;
            ik[0] = displayIk;
            parents[0] = displayParent;
            return MMS_OK;
        }, [&](const MmsDisplayKeyBatchV1& batch, const std::shared_ptr<plugins::SceneEditSourceProof>& proof) -> MmsResult {
            ++displayWrites;
            MmsSceneEditSourceV1 desc{plugins::Header<MmsSceneEditSourceV1>()};
            if (!manager->CanInvokeEdit() || !proof || proof->Query(desc) || !batch.source ||
                desc.source != batch.source || desc.kind != MMS_SCENE_EDIT_SOURCE_HOST_COMMAND ||
                !(desc.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE) || batch.modelCount != 1 ||
                !batch.models || batch.models == &displayTarget) return MMS_E_FAILED;
            const auto& copy = *batch.models;
            if (copy.count != displayChanges.size() || !copy.changes || copy.changes == displayChanges.data() ||
                std::memcmp(&copy.expected, &displayTarget.expected, sizeof(copy.expected)) ||
                std::memcmp(copy.changes, displayChanges.data(), copy.count * sizeof(*copy.changes))) return MMS_E_FAILED;
            const auto* edits = copy.changes;
            if (edits[0].before != displayRow.visible || edits[1].before != displayIk ||
                std::memcmp(&edits[2].beforeParent, &displayParent, sizeof(displayParent))) return MMS_E_STALE;
            retained = proof;
            submitted = batch.source;
            displayRow.visible = edits[0].after;
            displayIk = edits[1].after;
            displayParent = edits[2].afterParent;
            return MMS_OK;
        }, [](const MmsDisplayKeyModelEditV1&, MmsDisplayKeyPreviewV1&, uint8_t*, uint32_t,
              MmsDisplayParentStateV1*, uint32_t) -> MmsResult {
            throw std::runtime_error("registered reads and final writes must not request a display preview");
        });
        const auto attach = [&](Access requested) {
            return requested == Access::None ? manager->AttachInternalPlugin(executable, identity)
                                             : manager->AttachInternalPlugin(executable, identity, requested);
        };
        CHECK(attach(access) == MMS_OK);
        for (const auto requested : {Access::None, Access::Read, Access::ReadWithLocalPose})
            CHECK(attach(requested) == (requested == access ? MMS_OK : MMS_E_CONFLICT));
        MmsModelMarksV1 sample{plugins::Header<MmsModelMarksV1>(), {{91, 92}, 3}};
        sample.modelSlot = UINT32_MAX;
        std::array<std::uint8_t, 3> bytes{sentinel, sentinel, sentinel};
        const auto read = [&] { return MMSFacadeReadModelMarks(&sample, bytes.data(), 3); };
        MmsBoneEditsV1 edits{plugins::Header<MmsBoneEditsV1>(),sample.object};
        edits.modelSlot = 6;
        const auto readEdits = [&] { return MMSFacadeReadBoneEdits(&edits, bytes.data(), 3); };
        const auto denied = [&](MmsResult result) {
            const auto before = sample;
            const auto original = edits;
            const auto saved = bytes;
            CHECK(read() == result);
            CHECK(readEdits() == result && !std::memcmp(&edits,&original,sizeof(edits)));
            CHECK(!std::memcmp(&sample, &before, sizeof(sample)) && bytes == saved);
        };
        MmsLocalPoseViewV1 pose{plugins::Header<MmsLocalPoseViewV1>(), sample.object};
        pose.modelSlot = UINT32_MAX;
        std::array<MmsLocalBonePoseV1, 3> rows{};
        rows.back().edited = sentinel;
        std::array<MmsId, 3> copiedIds{};
        copiedIds.back() = {sentinel, sentinel};
        const auto readPose = [&] { return MMSFacadeReadLocalBoneSamples(&pose, rows.data(), 2, nullptr); };
        const auto readPoseIds = [&] { return MMSFacadeReadLocalBoneSamples(&pose, rows.data(), 2, copiedIds.data()); };
        const auto poseRejected = [&](MmsResult result) {
            const auto before = pose;
            const auto saved = rows;
            const auto savedIds = copiedIds;
            CHECK(readPoseIds() == result && !std::memcmp(&pose, &before, sizeof(pose)) &&
                  !std::memcmp(copiedIds.data(), savedIds.data(), copiedIds.size() * sizeof(copiedIds[0])) &&
                  !std::memcmp(rows.data(), saved.data(), rows.size() * sizeof(rows[0])));
        };
        MmsBoneKeySetV1 keySet{plugins::Header<MmsBoneKeySetV1>(), sample.object};
        keySet.modelSlot = UINT32_MAX;
        std::array<MmsRegisteredBoneKeyV1, 4> copied{};
        copied.back().selected = sentinel;
        const auto keysRejected = [&](MmsResult result, uint32_t capacity = 3) {
            const auto before = keySet;
            const auto saved = copied;
            CHECK(MMSFacadeReadBoneKeys(&keySet, copied.data(), capacity) == result &&
                  !std::memcmp(&keySet, &before, sizeof(keySet)) &&
                  !std::memcmp(copied.data(), saved.data(), copied.size() * sizeof(copied[0])));
        };
        MmsMorphKeySetV1 morphSet{plugins::Header<MmsMorphKeySetV1>(), sample.object};
        morphSet.modelSlot = UINT32_MAX;
        std::array<MmsRegisteredMorphKeyV1, 5> registered{};
        registered.back().selected = sentinel;
        const auto morphKeysRejected = [&](MmsResult result, uint32_t capacity = 4) {
            const auto before = morphSet;
            const auto saved = registered;
            CHECK(MMSFacadeReadMorphKeys(&morphSet, registered.data(), capacity) == result &&
                  !std::memcmp(&morphSet, &before, sizeof(morphSet)) &&
                  !std::memcmp(registered.data(), saved.data(), registered.size() * sizeof(registered[0])));
        };
        MmsPoseTrackViewV1 trackView{plugins::Header<MmsPoseTrackViewV1>(), sample.object};
        trackView.modelSlot = UINT32_MAX;
        std::array<MmsPoseTrackStateV1, 6> states{};
        states.back().active = sentinel;
        const auto tracksRejected = [&](MmsResult result, uint32_t capacity = 6) {
            const auto before = trackView;
            const auto saved = states;
            CHECK(MMSFacadeReadTrackStates(&trackView, states.data(), capacity) == result &&
                  !std::memcmp(&trackView, &before, sizeof(before)) &&
                  !std::memcmp(states.data(), saved.data(), states.size() * sizeof(states[0])));
        };
        if (access != Access::None) {
            CHECK(read() == MMS_OK && source.reads == 1);
            CHECK(sample.projectEpoch == manager->Ui().Refresh().ProjectEpoch() && sample.modelSlot == 6 &&
                  sample.activeBone == 1 && sample.focusedBone == 1 && sample.boneCount == 2 &&
                  sample.displayMark == 0x81 && sample.morphPanel[2] == 2 && sample.morphCount == 3);
            CHECK(bytes[0] == 0x41 && bytes[1] == 0x80 && bytes[2] == sentinel);
            source.marks[1] = 0xff;
            CHECK(read() == MMS_OK && bytes[1] == 0xff && source.reads == 2);
            CHECK(readEdits() == MMS_OK && edits.available && edits.frame == -7 && edits.boneCount == 2 &&
                  edits.projectEpoch == sample.projectEpoch && bytes[0] == 0 && bytes[1] == 0x81 && bytes[2] == sentinel);
            source.edits[1] = 0;
            CHECK(readEdits() == MMS_OK && !bytes[1]);
        } else {
            denied(MMS_E_UNSUPPORTED);
            CHECK(!source.reads);
        }
        if (access == Access::ReadWithLocalPose) {
            CHECK(MMSFacadeReadLocalBoneSamples(&pose, nullptr, 0, nullptr) == MMS_OK && poseReads == 1);
            CHECK(pose.projectEpoch == sample.projectEpoch && pose.sceneRevision == 42 && pose.modelSlot == 6 &&
                  pose.frame == -7 && pose.boneCount == 2 && pose.flags == MMS_POSE_HAS_EDITS &&
                  pose.physicsMode == 3 && !pose.reserved);
            CHECK(readPose() == MMS_OK && !std::memcmp(rows.data(), local.data(), sizeof(rows[0]) * 2) &&
                  rows.back().edited == sentinel);
            CHECK(MMSFacadeReadLocalBoneSamples(&pose, rows.data(), 2, reinterpret_cast<MmsId*>(&pose)) == MMS_E_ARGUMENT);
            CHECK(MMSFacadeReadLocalBoneSamples(&pose, rows.data(), 2, reinterpret_cast<MmsId*>(rows.data())) == MMS_E_ARGUMENT &&
                  poseReads == 2);
            local[1].translation[0] = 7.5f;
            CHECK(readPoseIds() == MMS_OK && rows[1].translation[0] == 7.5f && poseReads == 3 &&
                  !std::memcmp(copiedIds.data(), boneIds.data(), boneIds.size() * sizeof(boneIds[0])) &&
                  copiedIds.back().lo == sentinel && copiedIds.back().hi == sentinel && rows.back().edited == sentinel);
            ++pose.object.generation;
            poseRejected(MMS_E_STALE);
            --pose.object.generation;
            CHECK(poseReads == 4);
            MmsLocalPoseViewV1 context{plugins::Header<MmsLocalPoseViewV1>()};
            context.modelSlot = UINT32_MAX;
            CHECK(MMSFacadeReadLocalBoneSamples(&context,rows.data(),1,nullptr)==MMS_E_ARGUMENT && poseReads==4);
            CHECK(MMSFacadeReadLocalBoneSamples(&context,nullptr,0,nullptr)==MMS_OK && poseReads==5 &&
                  context.frame==-7 && context.physicsMode==3 && context.sceneRevision==42 &&
                  context.projectEpoch==sample.projectEpoch && !context.flags && !context.boneCount);
            keysRejected(MMS_E_ARGUMENT, 0);
            CHECK(MMSFacadeReadBoneKeys(&keySet, reinterpret_cast<MmsRegisteredBoneKeyV1*>(&keySet), 1) ==
                  MMS_E_ARGUMENT && !keyReads);
            keysRejected(MMS_E_MEMORY, 2);
            CHECK(MMSFacadeReadBoneKeys(&keySet, nullptr, 0) == MMS_OK && keyReads == 2);
            CHECK(keySet.projectEpoch == sample.projectEpoch && keySet.sceneRevision == pose.sceneRevision &&
                  keySet.modelSlot == 6 && keySet.frame == -7 && keySet.poolGeneration == UINT64_C(0x100000003) &&
                  keySet.boneCount == 2 && keySet.keyCount == 3 && keySet.slotCount == 5 && keySet.capacity == 8);
            CHECK(MMSFacadeReadBoneKeys(&keySet, copied.data(), 3) == MMS_OK &&
                  !std::memcmp(copied.data(), keys.data(), keys.size() * sizeof(keys[0])) &&
                  copied.back().selected == sentinel);
            ++keySet.object.generation;
            keysRejected(MMS_E_STALE);
            --keySet.object.generation;
            CHECK(keyReads == 4);
            morphKeysRejected(MMS_E_ARGUMENT, 0);
            CHECK(MMSFacadeReadMorphKeys(&morphSet, reinterpret_cast<MmsRegisteredMorphKeyV1*>(&morphSet), 1) ==
                  MMS_E_ARGUMENT && !morphKeyReads);
            morphKeysRejected(MMS_E_MEMORY, 3);
            CHECK(MMSFacadeReadMorphKeys(&morphSet, nullptr, 0) == MMS_OK && morphKeyReads == 2);
            CHECK(morphSet.projectEpoch == sample.projectEpoch && morphSet.sceneRevision == pose.sceneRevision &&
                  morphSet.modelSlot == 6 && morphSet.frame == -7 && morphSet.poolGeneration == 7 &&
                  morphSet.morphCount == sample.morphCount && morphSet.keyCount == 4 &&
                  morphSet.slotCount == 8 && morphSet.capacity == 16);
            CHECK(MMSFacadeReadMorphKeys(&morphSet, registered.data(), 4) == MMS_OK &&
                  !std::memcmp(registered.data(), morphKeys.data(), morphKeys.size() * sizeof(morphKeys[0])) &&
                  registered.back().selected == sentinel);
            ++morphSet.object.generation;
            morphKeysRejected(MMS_E_STALE);
            --morphSet.object.generation;
            CHECK(morphKeyReads == 4);
            MmsLocalMorphViewV1 weights{plugins::Header<MmsLocalMorphViewV1>(), sample.object};
            weights.modelSlot = morphSet.modelSlot;
            std::array<float, 3> localWeights{};
            CHECK(MMSFacadeReadLocalMorphs(&weights, localWeights.data(), 3) == MMS_OK &&
                  weights.poolGeneration == morphSet.poolGeneration && weights.morphCount == morphSet.morphCount &&
                  localWeights[1] == 1.5f && registered[2].weight == .625f);
            tracksRejected(MMS_E_ARGUMENT, 0);
            trackView.reserved = 1;
            tracksRejected(MMS_E_ARGUMENT);
            trackView.reserved = 0;
            CHECK(MMSFacadeReadTrackStates(&trackView, reinterpret_cast<MmsPoseTrackStateV1*>(&trackView), 1) ==
                  MMS_E_ARGUMENT && !trackReads);
            tracksRejected(MMS_E_MEMORY, 4);
            CHECK(MMSFacadeReadTrackStates(&trackView, nullptr, 0) == MMS_OK && trackReads == 2);
            CHECK(trackView.projectEpoch == sample.projectEpoch && trackView.sceneRevision == pose.sceneRevision &&
                  trackView.modelSlot == 6 && trackView.frame == pose.frame &&
                  trackView.boneCount == keySet.boneCount && trackView.morphCount == morphSet.morphCount &&
                  trackView.bonePoolGeneration == keySet.poolGeneration &&
                  trackView.morphPoolGeneration == morphSet.poolGeneration &&
                  trackView.flags == (MMS_POSE_HAS_BONE_CURSORS | MMS_POSE_HAS_MORPH_ACTIVE));
            CHECK(MMSFacadeReadTrackStates(&trackView, states.data(), 6) == MMS_OK &&
                  !std::memcmp(states.data(), tracks.data(), tracks.size() * sizeof(tracks[0])) &&
                  states.back().active == sentinel);
            ++trackView.object.generation;
            tracksRejected(MMS_E_STALE);
            --trackView.object.generation;
            CHECK(trackReads == 4);
            MmsDisplayKeySetV1 display{plugins::Header<MmsDisplayKeySetV1>(), sample.object};
            display.modelSlot = UINT32_MAX;
            CHECK(MMSFacadeReadDisplayKeys(&display,nullptr,0,nullptr,0,nullptr,0) == MMS_OK &&
                  display.frame == trackView.frame && display.poolGeneration == trackView.displayPoolGeneration &&
                  display.modelSlot == 6 && display.capacity == 4 && trackView.keyframeSlotCursor == 501);
            MmsRegisteredDisplayKeyV1 row{};
            uint8_t enabled = 0;
            MmsDisplayParentV1 parent{};
            CHECK(MMSFacadeReadDisplayKeys(&display,&row,1,&enabled,1,nullptr,0) == MMS_E_MEMORY &&
                  !row.visible && !enabled);
            CHECK(MMSFacadeReadDisplayKeys(&display,&row,1,&enabled,1,&parent,1) == MMS_OK &&
                  row.visible == 0x82 && row.selected == 0x81 && enabled == 0x83 && parent.modelIndex == -1);
            for (auto& edit : displayChanges) edit.expected = row;
            displayChanges[0].field = MMS_DISPLAY_EDIT_VISIBLE;
            displayChanges[0].before = row.visible;
            displayChanges[0].after = 1;
            displayChanges[1].field = MMS_DISPLAY_EDIT_IK;
            displayChanges[1].before = enabled;
            displayChanges[2].field = MMS_DISPLAY_EDIT_PARENT;
            displayChanges[2].beforeParent = parent;
            displayChanges[2].afterParent = {-2,0};
            displayTarget = {display, 3, 0, displayChanges.data()};
        } else {
            poseRejected(MMS_E_UNSUPPORTED);
            MmsDisplayKeySetV1 display{plugins::Header<MmsDisplayKeySetV1>(), sample.object};
            CHECK(MMSFacadeReadDisplayKeys(&display,nullptr,0,nullptr,0,nullptr,0) == MMS_E_UNSUPPORTED);
            keysRejected(MMS_E_UNSUPPORTED);
            morphKeysRejected(MMS_E_UNSUPPORTED);
            tracksRejected(MMS_E_UNSUPPORTED);
            CHECK(!poseReads && !keyReads && !morphKeyReads && !trackReads);
        }
        delta = {registered[2], registered[2]};
        delta.after.weight = -.375f;
        delta.after.selected = 1;
        target = {morphSet, 1, 0, &delta};
        model.object = morphSet.object;
        model.modelSlot = morphSet.modelSlot;
        model.morphPoolGeneration = morphSet.poolGeneration;
        model.morphs = &weight;
        model.morphEditCount = 1;
        model.morphKeys = &target;
        mixed.projectEpoch = morphSet.projectEpoch;
        mixed.sceneRevision = morphSet.sceneRevision;
        mixed.frame = morphSet.frame;
        mixed.modelCount = 1;
        mixed.models = &model;
        mixed.morphKeyCount = 1;
        MmsMorphKeyBatchV1 request{plugins::Header<MmsMorphKeyBatchV1>(), 0, 1, 0, &target};
        const auto submit = [&] { return MMSFacadeApplyMorphKeys(&request); };
        MmsDisplayKeyBatchV1 displayBatch{plugins::Header<MmsDisplayKeyBatchV1>(), 0, 1, 0, &displayTarget};
        const auto submitDisplay = [&] { return MMSFacadeApplyDisplayKeys(&displayBatch); };
        MmsSceneEditSourceV1 expired{plugins::Header<MmsSceneEditSourceV1>()};
        if (access == Access::ReadWithLocalPose) {
            struct CommandSource final : plugins::SceneEditSourceProof {
                uint32_t flags = MMS_SCENE_EDIT_SOURCE_READABLE;
                MmsResult Query(MmsSceneEditSourceV1& out) const noexcept override {
                    out = {plugins::Header<MmsSceneEditSourceV1>(), 0, MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, flags};
                    return MMS_OK;
                }
                std::uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
            };
            CHECK(submit() == MMS_E_NOT_READY && submitMixed() == MMS_E_NOT_READY && !morphWrites && !mixedWrites);
            CHECK(submitDisplay() == MMS_E_NOT_READY && !displayWrites);
            auto proof = std::make_shared<CommandSource>();
            auto scope = manager->EnterHostSceneEditSource(proof);
            CHECK(scope && scope->Handle() && submit() == MMS_E_NOT_READY && !morphWrites);
            CHECK(submitMixed() == MMS_E_NOT_READY && !mixedWrites);
            CHECK(submitDisplay() == MMS_E_NOT_READY && !displayWrites);
            proof->flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
            MmsResult workerResult = MMS_OK;
            std::thread worker([&] { workerResult = submitDisplay(); });
            worker.join();
            CHECK(workerResult == MMS_E_THREAD && !displayWrites);
            displayBatch.source = scope->Handle();
            CHECK(submitDisplay() == MMS_E_ARGUMENT && !displayWrites);
            displayBatch.source = 0;
            ++displayTarget.expected.projectEpoch;
            CHECK(submitDisplay() == MMS_E_STALE && !displayWrites);
            --displayTarget.expected.projectEpoch;
            displayTarget.expected.reserved = 1;
            CHECK(submitDisplay() == MMS_E_ARGUMENT && !displayWrites);
            displayTarget.expected.reserved = 0;
            displayTarget.changes = nullptr;
            CHECK(submitDisplay() == MMS_E_ARGUMENT && !displayWrites);
            displayTarget.changes = displayChanges.data();
            CheckDisplayKeyBudget(displayBatch);
            CHECK(!displayWrites);
            CHECK(submitDisplay() == MMS_OK && displayWrites == 1 && !displayBatch.source &&
                  submitted == scope->Handle() && !manager->CanInvokeEdit());
            const auto displayProof = retained;
            CHECK(submitDisplay() == MMS_E_STALE && displayWrites == 2);
            MmsRegisteredDisplayKeyV1 readback{};
            MmsDisplayParentV1 binding{};
            uint8_t enabled = sentinel;
            auto display = displayTarget.expected;
            CHECK(MMSFacadeReadDisplayKeys(&display,&readback,1,&enabled,1,&binding,1) == MMS_OK &&
                  readback.visible == 1 && readback.selected == 0x81 && !enabled &&
                  binding.modelIndex == -2 && !binding.boneIndex);
            ++target.expected.projectEpoch;
            CHECK(submit() == MMS_E_STALE && !morphWrites);
            --target.expected.projectEpoch;
            target.changes = nullptr;
            CHECK(submit() == MMS_E_ARGUMENT && !morphWrites);
            target.changes = &delta;
            CHECK(submit() == MMS_OK && morphWrites == 1 && !request.source && retained &&
                  submitted == scope->Handle() && !manager->CanInvokeEdit());
            CHECK(submit() == MMS_E_STALE && morphWrites == 2);
            CHECK(MMSFacadeReadMorphKeys(&morphSet, registered.data(), 4) == MMS_OK &&
                  !std::memcmp(&registered[2], &delta.after, sizeof(delta.after)) &&
                  registered[1].next == 7 && registered.back().selected == sentinel);
            scope.reset();
            CHECK(retained->Query(expired) == MMS_E_STALE && submit() == MMS_E_NOT_READY && morphWrites == 2);
            CHECK(displayProof && displayProof->Query(expired) == MMS_E_STALE &&
                  submitDisplay() == MMS_E_NOT_READY && displayWrites == 2);
            const auto old = retained;
            auto next = manager->EnterHostSceneEditSource(proof);
            CHECK(next && next->Handle() && next->Handle() != submitted && old->Query(expired) == MMS_E_STALE);
            delta.before = registered[2];
            delta.after = delta.before;
            delta.after.weight = .375f;
            const auto reject = [&](MmsResult result) {
                CHECK(submitMixed() == result && !mixedWrites && !manager->CanInvokeEdit());
            };
            const auto stale = [&](auto& field) {
                ++field;
                reject(MMS_E_STALE);
                --field;
            };
            stale(target.expected.object.id.lo);
            stale(target.expected.object.id.hi);
            stale(target.expected.object.generation);
            stale(target.expected.modelSlot);
            stale(target.expected.frame);
            stale(target.expected.sceneRevision);
            stale(target.expected.projectEpoch);
            stale(target.expected.poolGeneration);
            model.morphPoolGeneration = 0;
            reject(MMS_E_ARGUMENT);
            model.morphPoolGeneration = morphSet.poolGeneration;
            --target.expected.h.size;
            reject(MMS_E_ARGUMENT);
            ++target.expected.h.size;
            target.reserved = 1;
            reject(MMS_E_ARGUMENT);
            target.reserved = 0;
            target.changes = nullptr;
            reject(MMS_E_ARGUMENT);
            target.count = 0;
            reject(MMS_E_ARGUMENT);
            target.count = 1;
            target.changes = &delta;
            mixed.morphKeyCount = 0;
            reject(MMS_E_ARGUMENT);
            mixed.morphKeyCount = 2;
            reject(MMS_E_ARGUMENT);
            mixed.morphKeyCount = UINT64_MAX;
            reject(MMS_E_MEMORY);
            mixed.morphKeyCount = 1;
            CheckMixedPoseBudget(mixed);
            CHECK(!mixedWrites && submitMixed() == MMS_OK && mixedWrites == 1 && !mixed.source &&
                  submitted == next->Handle() && old->Query(expired) == MMS_E_STALE);
            model.morphs = nullptr;
            model.morphEditCount = 0;
            CHECK(submitMixed() == MMS_OK && mixedWrites == 2 && !manager->CanInvokeEdit());
            next.reset();
            CHECK(retained->Query(expired) == MMS_E_STALE && submitMixed() == MMS_E_NOT_READY && mixedWrites == 2);
        } else {
            CHECK(submit() == MMS_E_UNSUPPORTED && submitMixed() == MMS_E_UNSUPPORTED && !morphWrites && !mixedWrites);
            CHECK(submitDisplay() == MMS_E_UNSUPPORTED && !displayWrites);
        }
        const auto lastPoseReads = poseReads;
        const auto lastKeyReads = keyReads;
        const auto lastMorphKeyReads = morphKeyReads;
        const auto lastTrackReads = trackReads;
        CHECK(manager->Stop());
        CHECK(submit() == MMS_E_NOT_READY && submitMixed() == MMS_E_NOT_READY &&
              (!retained || retained->Query(expired) == MMS_E_NOT_READY));
        CHECK(submitDisplay() == MMS_E_NOT_READY);
        denied(MMS_E_NOT_READY);
        poseRejected(MMS_E_NOT_READY);
        keysRejected(MMS_E_NOT_READY);
        morphKeysRejected(MMS_E_NOT_READY);
        tracksRejected(MMS_E_NOT_READY);
        manager.reset();
        CHECK(submit() == MMS_E_NOT_READY);
        CHECK(submitDisplay() == MMS_E_NOT_READY);
        denied(MMS_E_NOT_READY);
        poseRejected(MMS_E_NOT_READY);
        keysRejected(MMS_E_NOT_READY);
        morphKeysRejected(MMS_E_NOT_READY);
        tracksRejected(MMS_E_NOT_READY);
        CHECK(trackReads == lastTrackReads);
        CHECK(poseReads == lastPoseReads && keyReads == lastKeyReads && morphKeyReads == lastMorphKeyReads && !poseWrites);
        CHECK(!fixture.reads && !fixture.captures);
    }
}

void FreshManagerAfterDestroy(const fs::path& root, HMODULE executable) {
    Fixture fixture(root);
    {
        auto manager = fixture.Open();
        CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
        fixture.Project(MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE | MMS_SCENE_EDITOR_CHARACTER_HIDDEN);
        CHECK(manager->Stop());
        CHECK(manager->Stop());
    }
    const auto reads = fixture.reads;
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before && fixture.reads == reads && fixture.captures == 0);
}

void StopDuringRead(const fs::path& root, HMODULE executable) {
    Fixture fixture(root);
    auto manager = fixture.Open();
    CHECK(manager->AttachInternalPlugin(executable, identity) == MMS_OK);
    bool stopPending = false;
    fixture.duringRead = [&] { stopPending = !manager->Stop(); };
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    fixture.duringRead = {};
    CHECK(stopPending);
    CHECK(image.bytes == before && fixture.reads == 1 && fixture.captures == 0);
    CHECK(manager->Stop());
    CHECK(manager->Stop());
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before && fixture.reads == 1 && fixture.captures == 0);
}

fs::path Scratch(HMODULE executable) {
    std::wstring filename(32768, L'\0');
    const auto length = GetModuleFileNameW(executable, filename.data(), static_cast<DWORD>(filename.size()));
    CHECK(length && length < filename.size());
    filename.resize(length);
    const auto root = fs::path(filename).parent_path() /
        (L"facade-native-host-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(root));
    return root;
}
}

int main() {
    try {
        const auto executable = GetModuleHandleW(nullptr);
        CHECK(executable);
        CHECK(GetProcAddress(executable, "MMSPluginGetApi") == reinterpret_cast<FARPROC>(&MMSPluginGetApi));
        const auto scratch = Scratch(executable);
        std::printf("Evidence directory: %s\n", plugins::Utf8(scratch.native()).c_str());
        BindingAndRetirement(scratch / "normal", executable);
        ExplicitMemberAccess(scratch / "marks", executable);
        FreshManagerAfterDestroy(scratch / "fresh", executable);
        StopDuringRead(scratch / "inflight", executable);
        NoVisibleTestWindow();
        std::printf("Facade native host integration passed: %u checks; no scene capture or visible window\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
