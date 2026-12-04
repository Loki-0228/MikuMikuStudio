// Include after native_accessory_parent_history_checks.inc. This suite uses
// ordinary Initialize(false), the loaded Facade and the application's journal.
// It does not install a migration binding or replace the runtime admission gate.
#include "../src/plugins/legacy_scene_session.hpp"
#include "../src/plugins/legacy_native_client.hpp"
#include <array>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <vector>

namespace accessory_parent_legacy_checks {
using accessory_parent_checks::OrdinaryRuntime;
using accessory_parent_checks::Pair;
using namespace plugins;
using Intent = SharedHistory::NativeIntent;
using Mode = SharedHistory::RecordingMode;

struct Scene : accessory_parent_checks::Scene {
    std::array<D3DMATERIAL9, 2> ownedMaterials{};
    std::array<std::uint8_t, 2> ownedTextureTypes{};
    char ownedTexturePaths[2][2048]{};
    Scene() {
        for (unsigned i = 0; i < 2; ++i) {
            auto& record = i ? other : accessory;
            ownedMaterials[i].Diffuse = {float(i + 1) * .25f, .5f, .75f, 1.f};
            record.materialCount = 1; record.currentMaterial = 0;
            record.materials = &ownedMaterials[i]; record.textureTypes = &ownedTextureTypes[i];
            record.texturePaths = &ownedTexturePaths[i];
        }
    }
};

struct FacadeModule {
    HMODULE handle = nullptr;
    explicit FacadeModule(const wchar_t* path) {
        Check(path && *path, "ordinary legacy source requires an explicit Facade DLL path");
        const auto requested = std::filesystem::path(path);
        Check(requested.is_absolute() && std::filesystem::is_regular_file(requested) &&
            !_wcsicmp(requested.filename().c_str(), L"MMDFacade.dll"),
            "load the exact requested MMDFacade.dll instead of an installed compatibility copy");
        handle = LoadLibraryExW(requested.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!handle) std::fprintf(stderr, "Facade load failed: error=%lu path=%ls\n", GetLastError(), path);
        Check(handle != nullptr, "load the real Facade before ordinary plugin initialization");
        wchar_t loaded[32768]{};
        const auto count = GetModuleFileNameW(handle, loaded, _countof(loaded));
        Check(count && count < _countof(loaded) &&
            !_wcsicmp(std::filesystem::absolute(requested).lexically_normal().c_str(),
                std::filesystem::path(loaded).lexically_normal().c_str()) &&
            GetModuleHandleW(L"MMDFacade.dll") == handle,
            "the integration's Facade name resolves to this batch's exact loaded module");
        for (const char* name : {"MMSPluginGetApi", "MMSFacadeProjectEditorFlags", "MMSFacadeCaptureAccessoryParents",
                "MMSFacadeApplyAccessoryParents", "MMSFacadeCancelAccessoryParents", "MMSFacadeReleaseAccessoryParents"})
            Check(GetProcAddress(handle, name) != nullptr, "ordinary legacy source requires real native Facade exports");
        std::printf("  ordinary legacy source Facade: %ls\n", loaded); std::fflush(stdout);
    }
    ~FacadeModule() { if (handle) FreeLibrary(handle); }
};

void Ready(Scene& f, HMODULE facade) {
    Check(AttachFacadeNativeClient(facade) == MMS_OK,
        "confirm the already-loaded Facade is attached as the trusted native bridge after Initialize(false)");
    Check(NativeHistory(f.app.get()) && !BoundNativePoseHistory(f.app.get()) &&
        !f.history.UndoCount() && !f.history.RedoCount(),
        "ordinary Facade edits use the real application journal, with no migration journal authority");
    Check(!IsWindowVisible(f.app->MainWindow()), "ordinary legacy source fixture remains hidden");
    Check(NativeHistory(f.app.get())->Configure(Mode::ExplicitOnly, 32, 256ull * 1024 * 1024) == MMS_OK,
        "ordinary legacy source is an explicit commit even when adjustment recording is disabled");
    f.app->SceneModified() = f.app->RecordedFrameCountByte1() = 0;
}
bool Pair8(const Scene& f, int model, int bone) {
    return f.other.parentModel == model && f.other.parentBone == bone;
}
struct Image {
    std::shared_ptr<void> lease;
    MMDAppState* root = nullptr;
    mdl::AccessoryRecord* first = nullptr;
    mdl::AccessoryRecord* second = nullptr;
    explicit Image(LegacySceneSession& session, Scene& f) : lease(session.Acquire()) {
        root = static_cast<MMDAppState*>(lease.get());
        if (!root) std::fprintf(stderr, "ordinary LegacySceneSession::Acquire failed before parent edits\n");
        Check(root && root != &f.app->state, "the production session captures an owned root through the real Facade services");
        first = static_cast<mdl::AccessoryRecord*>(root->objectSlots[7]);
        second = static_cast<mdl::AccessoryRecord*>(root->objectSlots[8]);
        Check(first && second && first != &f.accessory && second != &f.other && first != second,
            "both editable accessory images are separate owned records, never live scene addresses");
        Check(first->parentModel == f.accessory.parentModel && first->parentBone == f.accessory.parentBone &&
            second->parentModel == f.other.parentModel && second->parentBone == f.other.parentBone,
            "owned before images preserve both complete native parent pairs");
        const std::array<mdl::AccessoryRecord*, 2> records{first, second};
        for (unsigned i = 0; i < records.size(); ++i) {
            const auto* record = records[i]; const auto* native = i ? &f.other : &f.accessory;
            Check(record->materialCount == 1 && record->materials && record->materials != native->materials &&
                record->textureTypes && record->textureTypes != native->textureTypes &&
                record->texturePaths && record->texturePaths != native->texturePaths &&
                !std::memcmp(record->materials, native->materials, sizeof(D3DMATERIAL9)) &&
                !std::memcmp(record->textureTypes, native->textureTypes, sizeof(std::uint8_t)) &&
                !std::memcmp(record->texturePaths, native->texturePaths, sizeof(f.ownedTexturePaths[i])),
                "complete before images contain relocated non-null material and texture pointers with owned content");
        }
        for (unsigned slot : {0u, 1u}) {
            auto* model = mdl::Mdl(static_cast<unsigned char*>(root->modelSlots[slot]));
            const auto* native = mdl::Mdl(f.app->ModelSlot(slot));
            Check(model && native && model != native && model->boneTable && model->boneTable != native->boneTable &&
                model->boneCount == native->boneCount,
                "owned model and bone identities are relocated independently of the live BIND sources");
        }
        for (unsigned slot : {7u, 8u}) Check(root->accKeyTracks[slot] &&
            root->accKeyTracks[slot] != f.app->AccessoryKeys(slot),
            "the parent transaction's captured key pointers belong to the owned mirror");
        Check(root->cameraKeyTrack && root->cameraKeyTrack != f.app->CameraKeys(),
            "the captured camera track is owned even though this transaction edits no camera keys");
    }
    void Change() {
        first->parentModel = 1; first->parentBone = 1;
        second->parentModel = 0; second->parentBone = 1;
    }
    void Baseline(int firstModel, int firstBone, int secondModel, int secondBone) const {
        Check(root->objectSlots[7] == first && root->objectSlots[8] == second &&
            first->parentModel == firstModel && first->parentBone == firstBone &&
            second->parentModel == secondModel && second->parentBone == secondBone,
            "session cleanup restores only its owned pointer identities and parent images");
    }
};
struct Unrelated {
    std::array<mdl::AccessoryRecord, 2> accessories;
    std::array<std::vector<mdl::AccessoryKey>, 2> keys;
    std::array<std::uint64_t, 2> pools;
    std::array<D3DMATERIAL9, 2> materials;
    std::array<std::uint8_t, 2> textureTypes;
    std::array<unsigned char, 4096> texturePaths{};
    std::vector<mdl::CameraKey> cameraKeys;
    std::uint64_t cameraPool, firstModel, secondModel;
    NumpadView camera;
    unsigned model, accessory;
    int frame;
    std::array<unsigned char, 4> globalSelection;
    explicit Unrelated(Scene& f) : accessories{f.accessory, f.other},
        keys{GlobalRegistrationKeys(f.app->AccessoryKeys(7)), GlobalRegistrationKeys(f.app->AccessoryKeys(8))},
        pools{mdl::KeyPoolIdentity(f.app->AccessoryKeys(7)), mdl::KeyPoolIdentity(f.app->AccessoryKeys(8))},
        materials(f.ownedMaterials), textureTypes(f.ownedTextureTypes),
        cameraKeys(GlobalRegistrationKeys(f.app->CameraKeys())), cameraPool(mdl::KeyPoolIdentity(f.app->CameraKeys())),
        firstModel(f.first.Digest()), secondModel(f.second.Digest()), camera(NumpadRead(*f.app)),
        model(f.app->SelectedModelSlot()), accessory(f.app->SelectedAccessorySlot()), frame(f.app->CurrentFrame()),
        globalSelection{f.app->state.globalTrackSelected[0], f.app->state.globalTrackSelected[1],
            f.app->state.globalTrackSelected[2], f.app->state.globalTrackSelected[3]} {
        std::memcpy(texturePaths.data(), f.ownedTexturePaths, texturePaths.size());
    }
    void Current(Scene& f, bool checkFrame = true) const {
        std::array<mdl::AccessoryRecord, 2> records{f.accessory, f.other};
        for (unsigned i = 0; i < records.size(); ++i) {
            records[i].parentModel = accessories[i].parentModel;
            records[i].parentBone = accessories[i].parentBone;
        }
        Check(AccessoryHudSame(records[0], accessories[0]) && AccessoryHudSame(records[1], accessories[1]) &&
            GlobalRegistrationSame(f.app->AccessoryKeys(7), keys[0]) && GlobalRegistrationSame(f.app->AccessoryKeys(8), keys[1]) &&
            mdl::KeyPoolIdentity(f.app->AccessoryKeys(7)) == pools[0] && mdl::KeyPoolIdentity(f.app->AccessoryKeys(8)) == pools[1] &&
            !std::memcmp(materials.data(), f.ownedMaterials.data(), sizeof(materials)) && textureTypes == f.ownedTextureTypes &&
            !std::memcmp(texturePaths.data(), f.ownedTexturePaths, texturePaths.size()) &&
            GlobalRegistrationSame(f.app->CameraKeys(), cameraKeys) && mdl::KeyPoolIdentity(f.app->CameraKeys()) == cameraPool &&
            f.first.Digest() == firstModel && f.second.Digest() == secondModel && NumpadSame(NumpadRead(*f.app), camera) &&
            f.app->SelectedModelSlot() == model && f.app->SelectedAccessorySlot() == accessory &&
            (!checkFrame || f.app->CurrentFrame() == frame) && globalSelection == std::array<unsigned char, 4>{
                f.app->state.globalTrackSelected[0], f.app->state.globalTrackSelected[1],
                f.app->state.globalTrackSelected[2], f.app->state.globalTrackSelected[3]},
            "ordinary parent source preserves all unrelated records, keys, selection, local pose and camera state");
    }
};
struct JournalState {
    size_t undo, redo;
    std::uint64_t bytes, revision = 0;
    explicit JournalState(SharedHistory& history) : undo(history.UndoCount()), redo(history.RedoCount()), bytes(history.RetainedBytes()) {
        Check(history.Revision(revision) == MMS_OK, "read ordinary source journal revision");
    }
    void Same(SharedHistory& history) const {
        std::uint64_t actual = 0;
        Check(history.UndoCount() == undo && history.RedoCount() == redo && history.RetainedBytes() == bytes &&
            history.Revision(actual) == MMS_OK && actual == revision,
            "a rejected source keeps every ordinary history node, redo entry, byte charge and revision");
    }
};

void CommitTwo(Scene& f, SharedHistory& journal) {
    LegacySceneSession session(*f.app, journal, LegacySceneSession::Scope::Ordinary);
    Check(session.Begin(Intent::ExplicitCommit) == MMS_OK, "begin actual ordinary legacy explicit commit");
    Image image(session, f); image.Change();
    const auto outcome = session.End();
    if (outcome.result != MMS_OK || !outcome.committed)
        std::fprintf(stderr, "ordinary parent End: result=%d committed=%u provider=%u finished=%u\n",
            int(outcome.result), unsigned(outcome.committed), unsigned(outcome.effectsAppliedByProvider), unsigned(outcome.finishedOuterCallback));
    Check(outcome.result == MMS_OK && outcome.committed && outcome.finishedOuterCallback && outcome.effectsAppliedByProvider,
        "real Session to Facade to native Manager setter publishes both rows through the ordinary provider");
    Check(Pair(f, 1, 1) && Pair8(f, 0, 1), "the real bridge commits both complete parent pairs");
    Check(session.Retire() && !session.Acquire(), "retire the originating source before subsequent history traversal");
}

void OrdinaryCommitAndLifetime(HMODULE facade) {
    Scene f; OrdinaryRuntime runtime(*f.app); Ready(f, facade);
    auto& journal = *NativeHistory(f.app.get());
    Unrelated invariant(f);
    std::weak_ptr<void> oldStorage;
    {
        auto session = std::make_unique<LegacySceneSession>(*f.app, journal, LegacySceneSession::Scope::Ordinary);
        Check(session->Begin(Intent::ExplicitCommit) == MMS_OK, "ordinary source starts without NativePoseTestBinding");
        Image image(*session, f); oldStorage = image.lease;
        image.Change();
        Check(Pair(f, 0, 0) && Pair8(f, -1, 0) && !journal.UndoCount(),
            "two legacy writes remain private before End");
        const auto outcome = session->End();
        if (outcome.result != MMS_OK || !outcome.committed)
            std::fprintf(stderr, "ordinary parent first End: result=%d committed=%u provider=%u finished=%u\n",
                int(outcome.result), unsigned(outcome.committed), unsigned(outcome.effectsAppliedByProvider), unsigned(outcome.finishedOuterCallback));
        Check(outcome.result == MMS_OK && outcome.committed && outcome.finishedOuterCallback && outcome.effectsAppliedByProvider &&
            Pair(f, 1, 1) && Pair8(f, 0, 1) && journal.UndoCount() == 1 && !journal.RedoCount() &&
            journal.NextLabel(false) && *journal.NextLabel(false) == kAccessoryAttachmentHistoryLabel,
            "two raw legacy parent pairs become exactly one explicit node in the real ordinary journal");
        invariant.Current(f);
        Check(!session->Acquire() && session->Retire() && session->Begin(Intent::ExplicitCommit) == MMS_E_NOT_READY,
            "End closes acquisition and Retire permanently withdraws the source");
        image.lease.reset(); session.reset();
    }
    Check(oldStorage.expired(), "the committed native node does not keep the source session's mirror alive");
    Check(journal.History(false) == MMS_OK && Pair(f, 0, 0) && Pair8(f, -1, 0) &&
        !journal.UndoCount() && journal.RedoCount() == 1,
        "ordinary Undo restores both rows after source scope and session destruction");
    invariant.Current(f);
    Check(journal.History(true) == MMS_OK && Pair(f, 1, 1) && Pair8(f, 0, 1) &&
        journal.UndoCount() == 1 && !journal.RedoCount(),
        "ordinary Redo replays the whole node without querying or retaining the retired source");
    invariant.Current(f);
    Check(!BoundNativePoseHistory(f.app.get()) && !f.history.UndoCount() && !f.history.RedoCount(),
        "the migration fixture journal remains unused throughout ordinary source history");
    std::puts("PASS ordinary LegacySession/Facade/Manager parent source: one node and replay after source destruction");
}

void ObserverWithoutSource(HMODULE facade) {
    Scene f; OrdinaryRuntime runtime(*f.app); Ready(f, facade);
    auto& journal = *NativeHistory(f.app.get());
    CommitTwo(f, journal);
    Check(journal.History(false) == MMS_OK, "seed ordinary redo before a read-only legacy observer");
    const JournalState before(journal); Unrelated invariant(f);
    LegacySceneSession session(*f.app, journal, LegacySceneSession::Scope::Ordinary);
    Check(session.Begin(Intent::Adjustment) == MMS_OK, "ordinary observer enters without an explicit source scope");
    Image image(session, f);
    std::array<facade_native::ParentProjectionModel, 2> models{{{0, 0}, {1, 0}}};
    std::array<facade_native::ParentProjectionAccessory, 2> accessories{{
        {7, 0, {image.first, sizeof(*image.first)}}, {8, 0, {image.second, sizeof(*image.second)}}}};
    facade_native::ParentProjectionInput input{{sizeof(input), 1, 0}, 2, 2, models.data(), accessories.data()};
    MmsHandle token = UINT64_C(0xA55AA55AA55A);
    Check(CaptureFacadeAccessoryParents(input, token) == MMS_E_NOT_READY && token == UINT64_C(0xA55AA55AA55A),
        "the real Facade cannot obtain an editable source for an adjustment-only observer");
    image.Change();
    const auto outcome = session.End();
    Check(outcome.result == MMS_OK && !outcome.committed && outcome.finishedOuterCallback &&
        Pair(f, 0, 0) && Pair8(f, -1, 0), "ordinary observer writes are discarded without entering native parent publication");
    image.Baseline(0, 0, -1, 0); before.Same(journal); invariant.Current(f);
    Check(session.Retire() && journal.History(true) == MMS_OK && Pair(f, 1, 1) && Pair8(f, 0, 1),
        "a read-only callback cannot clear or poison the previous ordinary redo branch");
    std::puts("PASS ordinary observer has no source and cannot publish or destroy redo");
}

enum class Failure { Cancel, Retire, MixedField, OwnedMaterial, Pointer, RootPointer, MissingModel, MissingBone, Frame, Generation };
void RejectedSource(HMODULE facade, Failure kind) {
    Scene f; OrdinaryRuntime runtime(*f.app); Ready(f, facade);
    auto& journal = *NativeHistory(f.app.get());
    CommitTwo(f, journal);
    Check(journal.History(false) == MMS_OK && Pair(f, 0, 0) && Pair8(f, -1, 0),
        "seed a real ordinary redo node before source refusal");
    f.app->SceneModified() = f.app->RecordedFrameCountByte1() = 0;
    const JournalState before(journal); Unrelated invariant(f);
    LegacySceneSession session(*f.app, journal, LegacySceneSession::Scope::Ordinary);
    Check(session.Begin(Intent::ExplicitCommit) == MMS_OK, "begin source refusal against the real runtime journal");
    Image image(session, f); image.Change();
    const auto ownedBefore = *image.first;
    mdl::AccessoryRecord impostor{};
    D3DMATERIAL9 impostorMaterial{};
    MmsResult expected = MMS_E_STALE;
    switch (kind) {
    case Failure::Cancel:
        Check(session.Cancel() && !session.Acquire(), "cancel withdraws ordinary source acquisition before End");
        expected = MMS_E_FAILED; break;
    case Failure::Retire:
        Check(!session.Retire() && !session.Acquire(), "active ordinary retirement defers storage release while revoking its source");
        expected = MMS_E_NOT_READY; break;
    case Failure::MixedField:
        image.first->opacity += .125f;
        expected = MMS_E_UNSUPPORTED; break;
    case Failure::OwnedMaterial:
        static_cast<D3DMATERIAL9*>(image.first->materials)->Diffuse.r += .125f;
        expected = MMS_E_UNSUPPORTED; break;
    case Failure::Pointer:
        // A valid test-owned address, never an inaccessible sentinel pointer.
        image.first->materials = &impostorMaterial;
        expected = MMS_E_UNSUPPORTED; break;
    case Failure::RootPointer:
        impostor = *image.first; image.root->objectSlots[7] = &impostor;
        expected = MMS_E_UNSUPPORTED; break;
    case Failure::MissingModel:
        image.first->parentModel = 254;
        expected = MMS_E_NOT_FOUND; break;
    case Failure::MissingBone:
        image.first->parentBone = 99;
        expected = MMS_E_NOT_FOUND; break;
    case Failure::Frame:
        ++f.app->CurrentFrame(); break;
    case Failure::Generation:
        f.app->AdvanceSceneGeneration(); break;
    }
    const auto outcome = session.End();
    if (outcome.result != expected || outcome.committed)
        std::fprintf(stderr, "ordinary source refusal kind=%u actual=%d expected=%d committed=%u\n",
            unsigned(kind), int(outcome.result), int(expected), unsigned(outcome.committed));
    Check(outcome.result == expected && !outcome.committed && outcome.finishedOuterCallback &&
        !outcome.effectsAppliedByProvider && Pair(f, 0, 0) && Pair8(f, -1, 0),
        "a refused ordinary candidate cannot publish either accessory parent pair");
    image.Baseline(0, 0, -1, 0);
    Check(image.first->opacity == ownedBefore.opacity && !f.app->SceneModified() && !f.app->RecordedFrameCountByte1(),
        "refusal cleans the private mixed image without changing native appearance or dirty flags");
    Check(image.first->materials == ownedBefore.materials &&
        !std::memcmp(image.first->materials, &f.ownedMaterials[0], sizeof(D3DMATERIAL9)),
        "refusal restores the owned material pointer and bytes without touching the native material");
    before.Same(journal); invariant.Current(f, kind != Failure::Frame);
    Check(session.Retire() && !session.Acquire() && !BoundNativePoseHistory(f.app.get()) && !f.history.UndoCount(),
        "source refusal drains and retires without acquiring a migration binding");
    if (kind != Failure::Generation) {
        const int frame = f.app->CurrentFrame();
        Check(journal.History(true) == MMS_OK && Pair(f, 1, 1) && Pair8(f, 0, 1) && f.app->CurrentFrame() == frame,
            "source refusal preserves executable ordinary redo and never seeks the playhead");
    }
}
}

void NativeAccessoryParentLegacySourceChecks(const wchar_t* facadeDllPath) {
    using namespace accessory_parent_legacy_checks;
    FacadeModule facade(facadeDllPath);
    OrdinaryCommitAndLifetime(facade.handle);
    ObserverWithoutSource(facade.handle);
    for (auto kind : {Failure::Cancel, Failure::Retire, Failure::MixedField, Failure::OwnedMaterial, Failure::Pointer, Failure::RootPointer,
            Failure::MissingModel, Failure::MissingBone, Failure::Frame, Failure::Generation}) {
        std::printf("  ordinary legacy source rejection stage=%u\n", unsigned(kind)); std::fflush(stdout);
        RejectedSource(facade.handle, kind);
    }
    std::puts("PASS ordinary legacy source refusal, owned-image cleanup and redo checks (no final-gate injection)");
}
