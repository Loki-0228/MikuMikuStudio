#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/model_duplicate.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include <CommCtrl.h>
#include <d3d9.h>
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/pmm_project_settings.hpp"
#include "mikumikustudio/wave_audio_context.hpp"
#include "../../src/plugins/native_audio_history.hpp"
#include "../../src/plugins/native_pose_scope.hpp"
#include "../../src/plugins/shared_history.hpp"
#include "../../src/plugins/storage_store.hpp"
#include <mms/plugin.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace mikumikustudio {
bool WaveStreamRead(void* obj, void* buf, int bytes);
}

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

struct TestModel {
    std::unique_ptr<unsigned char[]> raw;
    std::vector<mikumikustudio::mdl::BoneRecord> bones;
    std::vector<unsigned char> physicsState;
    std::vector<mikumikustudio::mdl::MorphRecord> morphs;
    mikumikustudio::mdl::ModelRecord* m = nullptr;

    TestModel() {
        raw = std::make_unique<unsigned char[]>(sizeof(mikumikustudio::mdl::ModelRecord));
        std::memset(raw.get(), 0, sizeof(mikumikustudio::mdl::ModelRecord));
        m = mikumikustudio::mdl::Mdl(raw.get());
        bones.resize(2);
        std::memset(bones.data(), 0, bones.size() * sizeof(mikumikustudio::mdl::BoneRecord));
        // Bone 0: mother bone "全ての親" (SJIS)
        std::strcpy(bones[0].name, "\x91\x53\x82\xC4\x82\xCC\x90\x65");
        bones[0].rotQuat[3] = 1.0f;
        // Bone 1: regular bone
        std::strcpy(bones[1].name, "Center");
        bones[1].rotQuat[3] = 1.0f;
        physicsState.assign(2, 0);
        morphs.resize(2);
        std::memset(morphs.data(), 0, morphs.size() * sizeof(mikumikustudio::mdl::MorphRecord));

        m->boneCount = 2;
        m->boneTable = bones.data();
        m->bonePhysicsState = physicsState.data();
        m->morphCount = 2;
        m->morphs = morphs.data();
        m->boneKeys = mikumikustudio::mdl::BoneKeyPoolCreate(32);
        m->morphKeys = mikumikustudio::mdl::MorphKeyPoolCreate(32);
        m->displayKeys = mikumikustudio::mdl::KeyPoolCreate<mikumikustudio::mdl::DisplayKey>(16);
        m->edgeScale = 1.5f;
        m->loadComplete = 1;
    }
    ~TestModel() {
        if (m) {
            if (m->boneKeys) mikumikustudio::mdl::BoneKeyPoolDestroy(m->boneKeys);
            if (m->morphKeys) mikumikustudio::mdl::MorphKeyPoolDestroy(m->morphKeys);
            const auto count = mikumikustudio::mdl::KeyPoolCapacity(m->displayKeys);
            for (std::size_t i = 0; i < count; ++i) {
                std::free(m->displayKeys[i].ikStates);
                std::free(m->displayKeys[i].selectorStates);
            }
            mikumikustudio::mdl::KeyPoolDestroy(m->displayKeys);
        }
    }
};

#include "viewport_model_combo_checks.inc"

void TestObjectDuplicatedAbi() {
    static_assert(MMS_EVENT_OBJECT_DUPLICATED == 17u, "MMS_EVENT_OBJECT_DUPLICATED value");
    static_assert(sizeof(MmsObjectDuplicatedEventV1) == 64, "MmsObjectDuplicatedEventV1 size");
    CHECK(MMS_EVENT_OBJECT_DUPLICATED == 17u);
    CHECK(sizeof(MmsObjectDuplicatedEventV1) == 64);
}

void TestWaveStreamNegativeCursorSilence() {
    mikumikustudio::WaveAudioContext audio{};
    audio.format.wBitsPerSample = 16;
    audio.dataSize = 16;
    audio.readCursor = -12;
    audio.fileHandle = INVALID_HANDLE_VALUE;

    unsigned char buf[8]{0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA};
    CHECK(mikumikustudio::WaveStreamRead(&audio, buf, 8) == true);
    CHECK(audio.readCursor == -4);
    for (unsigned char b : buf) CHECK(b == 0x00u);

    // 8-bit silence is 0x80
    audio.format.wBitsPerSample = 8;
    audio.readCursor = -4;
    std::memset(buf, 0x11, sizeof(buf));
    CHECK(mikumikustudio::WaveStreamRead(&audio, buf, 4) == true);
    CHECK(audio.readCursor == 0);
    for (int i = 0; i < 4; ++i) CHECK(buf[i] == 0x80u);
}

void TestAudioOffsetHistoryAndPmm() {
    using namespace mikumikustudio;
    auto app = std::make_unique<MMDApp>();
    plugins::StorageStore storage;
    plugins::SharedHistory history(storage);
    plugins::NativePoseTestBinding binding(*app, history);

    // ExplicitOnly must STILL record audio offset moves (ExplicitCommit).
    CHECK(history.SetMode(plugins::SharedHistory::RecordingMode::ExplicitOnly) == MMS_OK);
    bool changed = false;
    CHECK(plugins::ApplyAudioStartFrame(*app, 45, changed) == MMS_OK && changed);
    CHECK(app->AudioStartFrame() == 45 && history.UndoCount() == 1);

    CHECK(plugins::ApplyAudioStartFrame(*app, -15, changed) == MMS_OK && changed);
    CHECK(app->AudioStartFrame() == -15 && history.UndoCount() == 2);

    // PMM Capture & Load round-trip
    auto doc = pmm_settings::Capture(*app);
    const auto* rec = pmm_extension::Find(doc, "org.mikumikustudio.audio.startFrame.v1");
    CHECK(rec != nullptr && rec->value.size() == 4);
    std::int32_t decoded = 0;
    std::memcpy(&decoded, rec->value.data(), 4);
    CHECK(decoded == -15);

    // Undo / Redo
    CHECK(history.History(false) == MMS_OK && app->AudioStartFrame() == 45);
    CHECK(history.History(false) == MMS_OK && app->AudioStartFrame() == 0);
    CHECK(history.History(true) == MMS_OK && app->AudioStartFrame() == 45);
}

void TestDisplayKeyOwnership() {
    using namespace mikumikustudio;
    TestModel src;
    const auto prepare = [](mdl::ModelRecord& model) {
        mdl::KeyPoolDestroy(model.displayKeys);
        model.ikChainCount = 2;
        model.boneOrderCount = 2;
        CHECK(mdl::DisplayKeyPoolEnsure(model, 1));
    };
    prepare(*src.m);
    const auto tail = mdl::KeyPoolCapacity(src.m->displayKeys);
    CHECK(mdl::DisplayKeyPoolEnsure(*src.m, tail + 1));
    auto& first = src.m->displayKeys[0];
    first.next = static_cast<std::uint32_t>(tail);
    first.ikStates[1] = 0;
    first.selectorStates[1] = {5, 6};
    auto& last = src.m->displayKeys[tail];
    last.frame = 15;
    last.visible = 0;
    last.allocated = 1;
    last.ikStates[0] = 0;
    last.selectorStates[0] = {7, 3};
    {
        TestModel copy;
        prepare(*copy.m);
        auto* ownIk = copy.m->displayKeys[0].ikStates;
        auto* ownSelectors = copy.m->displayKeys[0].selectorStates;
        copy.m->ikChainCount = 1;
        model_duplicate::CloneModelAnimationAndAppearance(src.raw.get(), copy.raw.get());
        CHECK(mdl::KeyPoolCapacity(copy.m->displayKeys) == tail && copy.m->displayKeys[0].next == 0);
        copy.m->ikChainCount = src.m->ikChainCount;
        model_duplicate::CloneModelAnimationAndAppearance(src.raw.get(), copy.raw.get());
        CHECK(mdl::KeyPoolCapacity(copy.m->displayKeys) > tail);
        auto& head = copy.m->displayKeys[0];
        auto& end = copy.m->displayKeys[tail];
        CHECK(head.ikStates == ownIk && head.selectorStates == ownSelectors);
        CHECK(head.next == tail && head.ikStates[1] == 0 && head.selectorStates[1].boneIndex == 6);
        CHECK(end.frame == 15 && end.visible == 0 && end.allocated == 1);
        CHECK(end.ikStates && end.ikStates != last.ikStates && end.ikStates[0] == 0);
        CHECK(end.selectorStates && end.selectorStates != last.selectorStates && end.selectorStates[0].modelIndex == 7);
        head.ikStates[1] = 1;
        head.selectorStates[1].modelIndex = 8;
        end.selectorStates[0].boneIndex = 11;
        CHECK(first.ikStates[1] == 0 && first.selectorStates[1].modelIndex == 5);
        CHECK(last.selectorStates[0].boneIndex == 3);
        model_duplicate::CloneModelAnimationAndAppearance(src.raw.get(), copy.raw.get());
        CHECK(head.ikStates == ownIk && head.ikStates[1] == 0);
        CHECK(head.selectorStates == ownSelectors && head.selectorStates[1].modelIndex == 5);
    }
    CHECK(first.ikStates[1] == 0 && last.selectorStates[0].boneIndex == 3);
}

void TestModelCloneAndLinkedSync() {
    using namespace mikumikustudio;
    auto app = std::make_unique<MMDApp>();
    TestModel src, copy;
    app->state.modelSlots[0] = src.raw.get();
    app->state.modelSlots[1] = copy.raw.get();

    const MmsObjectRef srcId = plugins::SceneObjectIdentity(src.raw.get());
    const MmsObjectRef copyId = plugins::SceneObjectIdentity(copy.raw.get());
    CHECK((srcId.id.lo || srcId.id.hi) && (copyId.id.lo || copyId.id.hi));

    // Set distinct pose/morph/edge on source
    src.bones[0].trans[0] = 1.0f;
    src.bones[1].trans[0] = 5.0f;
    src.bones[1].trans[1] = 2.5f;
    src.morphs[0].value = 0.75f;
    src.m->edgeScale = 2.25f;

    model_duplicate::CloneModelAnimationAndAppearance(src.raw.get(), copy.raw.get());
    CHECK(std::fabs(copy.bones[1].trans[0] - 5.0f) < 1e-6f);
    CHECK(std::fabs(copy.morphs[0].value - 0.75f) < 1e-6f);
    CHECK(std::fabs(copy.m->edgeScale - 2.25f) < 1e-6f);

    // Link copy -> src with frameOffset = 0; move copy's mother bone to x = 20
    app->modelLinks.push_back({copyId.id.lo, copyId.id.hi, srcId.id.lo, srcId.id.hi, 0, true, 0});
    copy.bones[0].trans[0] = 20.0f;

    // Modify source bone 1 and morph 1, then sync
    src.bones[1].trans[0] = -3.0f;
    src.morphs[1].value = 0.5f;
    model_duplicate::SyncLinkedModels(app.get(), 0.0);

    // Copy bone 1 and morph 1 synced, while copy's mother bone stays at x = 20!
    CHECK(std::fabs(copy.bones[1].trans[0] - (-3.0f)) < 1e-6f);
    CHECK(std::fabs(copy.morphs[1].value - 0.5f) < 1e-6f);
    CHECK(std::fabs(copy.bones[0].trans[0] - 20.0f) < 1e-6f);

    // SetLinkFrameOffset & PMM round-trip
    CHECK(model_duplicate::SetLinkFrameOffset(app.get(), 1, -12));
    CHECK(app->modelLinks[0].frameOffset == -12);
    CHECK(model_duplicate::SetLinkEnabled(app.get(), 1, false));
    CHECK(!app->modelLinks[0].enabled);

    pmm_extension::Document doc;
    model_duplicate::CapturePmm(*app, doc);
    app->modelLinks.clear();
    model_duplicate::LoadPmm(*app, doc);
    CHECK(app->modelLinks.size() == 1);
    CHECK(app->modelLinks[0].frameOffset == -12 && !app->modelLinks[0].enabled);

    // Unlink
    CHECK(model_duplicate::UnlinkModel(app.get(), 1));
    CHECK(app->modelLinks.empty());

    // Source removal auto-prunes link
    app->modelLinks.push_back({copyId.id.lo, copyId.id.hi, srcId.id.lo, srcId.id.hi, 0, true, 0});
    app->state.modelSlots[0] = nullptr;
    model_duplicate::SyncLinkedModels(app.get(), 0.0);
    CHECK(app->modelLinks.empty());
    app->state.modelSlots[1] = nullptr;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        const bool remap = argc == 3 && !std::wcscmp(argv[1], L"--surface-shortcuts");
        CHECK(argc == 1 || remap);
        if (remap) {
            // This mode writes preferences. Only run a copied EXE with a fresh data directory.
            namespace fs = std::filesystem;
            wchar_t module[32768]{};
            const auto length = GetModuleFileNameW(nullptr, module, 32768);
            CHECK(length && length < 32768);
            const auto directory = fs::canonical(fs::path(module).parent_path());
            CHECK(fs::equivalent(directory, fs::canonical(argv[2])));
            const auto path = mikumikustudio::system_settings::Path();
            CHECK(path == directory / L"data" / L"settings.json" && !fs::exists(path.parent_path()));
        }
        TestViewportModelCombo(remap);
        if (remap) {
            std::printf("surface shortcut tests passed (%u checks)\n", checks);
            return 0;
        }
        TestObjectDuplicatedAbi();
        TestWaveStreamNegativeCursorSilence();
        TestAudioOffsetHistoryAndPmm();
        TestDisplayKeyOwnership();
        TestModelCloneAndLinkedSync();
        std::printf("audio_offset_model_duplicate_tests passed (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "audio_offset_model_duplicate_tests FAILED: %s\n", e.what());
        return 1;
    }
}
