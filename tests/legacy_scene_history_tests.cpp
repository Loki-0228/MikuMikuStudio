#include "mikumikustudio/negative_frames.hpp"
#include "../src/animation/negative_copy_source.hpp"
#include "../src/animation/negative_retime_authoring.hpp"
#include "../src/animation/native_camera_sampling.hpp"
#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "legacy_scene_history.hpp"
#include "legacy_scene_session.hpp"
#include "legacy_accessory_mesh.hpp"
#include "native_history_commands.hpp"
#include "native_bone_registration.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "legacy_main_data_binding.hpp"
#include "native_pose_scope.hpp"
#include "history_runtime.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/history_physics.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include "btBulletDynamicsCommon.h"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <thread>

namespace { thread_local int failAfter = -1; }
void* operator new(size_t n) {
    if (!failAfter) throw std::bad_alloc();
    if (failAfter > 0) --failAfter;
    if (auto* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

using namespace mikumikustudio;
using namespace mikumikustudio::plugins;
using Reference = mmp::MMDMainData;
static_assert(offsetof(Reference, camera_pos) == 0x36C);
static_assert(offsetof(Reference, camera_rot_x) == 0x348);
static_assert(offsetof(Reference, camera_rot_y) == 0x34C);
static_assert(offsetof(Reference, camera_rot_z) == 0x350);
static_assert(offsetof(Reference, camera_distance) == 0xA1900);
static_assert(offsetof(Reference, now_frame) == offsetof(MMDAppState, currentFrame));
static_assert(offsetof(Reference, camera_watch_model) == offsetof(MMDAppState, cameraParentModel));
static_assert(offsetof(Reference, camera_watch_bone) == offsetof(MMDAppState, cameraParentBone));
static_assert(offsetof(Reference, camera_mode) == 0x328);
static_assert(sizeof(mmp::BoneCurrentData) == sizeof(mdl::BoneRecord));
static_assert(offsetof(mmp::BoneCurrentData, keyframe_position) == offsetof(mdl::BoneRecord, trans));
static_assert(offsetof(mmp::BoneCurrentData, keyframe_rotation) == offsetof(mdl::BoneRecord, rotQuat));
namespace {
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct Scene {
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    StorageStore storage;
    SharedHistory history{storage};
    std::unique_ptr<NativePoseTestBinding> binding = std::make_unique<NativePoseTestBinding>(*app, history);
    std::shared_ptr<LegacySceneMemoryView> view = std::make_shared<LegacySceneMemoryView>();
    std::shared_ptr<const LegacySceneMemoryEdits> edits;
    Scene() {
        std::memset(&app->state, 0, sizeof(app->state));
        app->CameraMode() = 1; app->CameraParentModel() = -1; app->CameraParentBone() = 0;
        app->CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(4);
        app->CameraPositionX() = 1; app->CameraPositionY() = 2; app->CameraPositionZ() = 3;
        app->CameraPitch() = .1f; app->CameraYaw() = .2f; app->CameraRoll() = .3f; app->CameraDistance() = -20;
        Refresh();
    }
    ~Scene() { history.Reset(); mdl::KeyPoolDestroy(app->CameraKeys()); }
    void Refresh(bool geometry = false) {
        view->DiscardChanges();
        LegacyMemoryCapacities caps; caps.camera = mdl::KeyPoolCapacity(app->CameraKeys());
        caps.light = mdl::KeyPoolCapacity(app->LightKeys());
        caps.lightIdentity = mdl::KeyPoolIdentity(app->LightKeys());
        for (unsigned i = 0; i < kModelSlotCount; ++i) if (auto* m = mdl::Mdl(app->ModelSlot(i)))
            caps.models[i] = {mdl::BoneKeyCapacity(*m), mdl::MorphKeyCapacity(*m), mdl::KeyPoolCapacity(m->displayKeys), mdl::BoneKeyPoolIdentity(m->boneKeys), mdl::MorphKeyPoolIdentity(m->morphKeys)};
        view->Refresh(std::make_unique<LegacySceneMemory>(app->state, caps, app->SceneGeneration(), app->SceneRevision(), geometry, &app->SceneLight()));
    }
    Reference& Root() { return *static_cast<Reference*>(view->Root()); }
    void Capture() { edits = std::make_shared<LegacySceneMemoryEdits>(view->CaptureEdits()); }
    MmsResult Plan(std::shared_ptr<HistoryChange>& change) { Capture(); return PlanLegacySceneCameraEdit(*app, history, view, edits, change); }
    std::unique_ptr<SharedHistory::NativeTransaction> Prepare() {
        std::shared_ptr<HistoryChange> change;
        Check(Plan(change) == MMS_OK && change, "plan camera change");
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        Check(history.PrepareNative("legacy camera", change, transaction) == MMS_OK, "prepare camera transaction");
        return transaction;
    }
};
void RoundTrip() {
    Scene f;
    f.Root().camera_pos.x = 9; f.Root().camera_rot_y = .7f; f.Root().camera_distance = -55;
    auto transaction = f.Prepare();
    Check(f.app->CameraPositionX() == 1 && f.history.UndoCount() == 0, "preparation wrote camera authoring");
    std::weak_ptr<LegacySceneMemoryView> view = f.view;
    std::weak_ptr<const LegacySceneMemoryEdits> edits = f.edits;
    f.view.reset(); f.edits.reset();
    Check(!view.expired() && !edits.expired(), "prepared candidate lost its validation evidence");
    failAfter = 0;
    const auto result = f.history.CommitNative(std::move(transaction));
    failAfter = -1;
    Check(result == MMS_OK && view.expired() && edits.expired(), "commit allocated or history retained full view images");
    Check(f.app->CameraPositionX() == 9 && f.app->CameraYaw() == .7f && f.app->CameraDistance() == -55 &&
          f.history.UndoCount() == 1 && !f.history.LastPublicationRequiresPhysicsReset(), "camera transaction publication");
    // Undo changes only the fields this edit authored. Evaluated/other fields
    // and the current playhead are not restored from the old full snapshot.
    f.app->CameraPositionY() = 71; f.app->CurrentFrame() = 20;
    for (bool redo : {false, true, false, true}) {
        Check(f.history.History(redo) == MMS_OK, "camera common-history traversal");
        Check(f.app->CameraPositionX() == (redo ? 9 : 1) && f.app->CameraYaw() == (redo ? .7f : .2f) &&
              f.app->CameraDistance() == (redo ? -55 : -20) && f.app->CameraPositionY() == 71 &&
              f.app->CurrentFrame() == 20, "camera delta lost unrelated authoring or playhead");
    }
}
void Rejection() {
    bool Reference::* const editorFlags[] = {
        &Reference::ground_shadow_enabled, &Reference::character_transparency,
        &Reference::camera_light_tracking, &Reference::play_from_current_frame,
        &Reference::ground_shadow_transparency, &Reference::self_shadow_enabled,
        &Reference::black_background, &Reference::character_hidden, &Reference::menu_11c_flag,
        &Reference::menu_11d_flag, &Reference::show_wireframe
    };
    for (auto field : editorFlags) {
        Scene f;
        f.Root().camera_pos.x = 9;
        f.Root().*field = true;
        std::shared_ptr<HistoryChange> change;
        Check(f.Plan(change) == MMS_E_UNSUPPORTED && !change && f.history.UndoCount() == 0,
              "mixed camera and read-only editor flag edit was admitted");
        f.Refresh();
        Check(f.Root().camera_pos.x == 1 && !(f.Root().*field),
              "rejected edit changed the camera or editor flag");
    }
    for (int kind = 0; kind < 10; ++kind) {
        Scene f; f.Root().camera_pos.x = 9;
        if (kind == 0) ++f.Root().now_frame;
        if (kind == 1) f.Root().model_data[2] = reinterpret_cast<mmp::MMDModelData*>(UINT_PTR{1});
        if (kind == 2) f.Root().camera_pos.x = std::numeric_limits<float>::quiet_NaN();
        if (kind == 3) f.Root().camera_pos.x = 1.e8f;
        if (kind == 4) f.app->CameraPositionX() = 2;
        if (kind == 5) f.app->SceneModified() = 1;
        if (kind == 6) f.app->AdvanceSceneGeneration();
        if (kind == 7) f.app->CurrentFrame() = 1;
        if (kind == 8) f.app->CameraParentBone() = 1;
        if (kind == 9) f.app->CameraMode() = 0;
        const auto expected = kind < 2 ? MMS_E_UNSUPPORTED : kind < 4 ? MMS_E_ARGUMENT : MMS_E_STALE;
        std::shared_ptr<HistoryChange> change;
        Check(f.Plan(change) == expected && !change && f.history.UndoCount() == 0,
              "unsupported, invalid or stale camera edit was admitted");
        Check(f.app->CameraPositionX() == (kind == 4 ? 2 : 1) && f.app->CameraDistance() == -20,
              "rejected edit partially changed native fields");
    }
    for (int kind = 0; kind < 6; ++kind) {
        Scene f; f.Root().camera_pos.x = 9; auto transaction = f.Prepare();
        if (kind == 0) f.Root().camera_pos.y = 91;
        if (kind == 1) f.view->DiscardChanges();
        if (kind == 2) f.app->CameraPositionZ() = 13;
        if (kind == 3) f.app->CurrentFrame() = 3;
        if (kind == 4) f.app->AdvanceSceneGeneration();
        if (kind == 5) { NativePoseTestBinding nested(*f.app, f.history); }
        Check(f.history.CommitNative(std::move(transaction)) == MMS_E_STALE &&
              f.history.UndoCount() == 0 && f.app->CameraPositionX() == 1, "stale prepared camera edit published");
    }
    Scene f; f.Root().camera_pos.x = 9; f.Capture();
    std::shared_ptr<HistoryChange> change;
    MmsResult threadResult = MMS_OK;
    std::thread worker([&] { threadResult = PlanLegacySceneCameraEdit(*f.app, f.history, f.view, f.edits, change); });
    worker.join(); Check(threadResult == MMS_E_THREAD && !change, "foreign-thread write planning admitted");
    auto peer = std::make_unique<MMDApp>();
    std::memset(&peer->state, 0, sizeof(peer->state));
    { NativePoseTestBinding wrong(*peer, f.history);
      Check(PlanLegacySceneCameraEdit(*f.app, f.history, f.view, f.edits, change) == MMS_E_NOT_READY,
            "unbound host write planning admitted");
      Check(PlanLegacySceneCameraEdit(*peer, f.history, f.view, f.edits, change) == MMS_E_STALE,
            "different host accepted root source identity"); }
    f.Root().camera_key_frame[2].frame_no = 12;
    Check(f.Plan(change) == MMS_E_UNSUPPORTED && !change && f.app->CameraPositionX() == 1,
          "mixed camera scalar/key edit partially accepted");
    f.Refresh(); f.Root().camera_key_frame[2].frame_no = 12;
    Check(f.Plan(change) == MMS_E_UNSUPPORTED && !change, "non-root edit was not rejected explicitly");
    f.Refresh(); f.Root().camera_pos.x = 9;
    Check(f.Plan(change) == MMS_OK && change, "prepare evidence expiry fixture");
    f.edits.reset();
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    Check(f.history.PrepareNative("expired evidence", change, transaction) == MMS_E_STALE && !transaction,
          "expired initial evidence was accepted");
}
void EmptyAndBudget() {
    Scene f; f.Root().camera_pos.x = 9;
    Check(f.history.CommitNative(f.Prepare()) == MMS_OK && f.history.History(false) == MMS_OK, "seed redo branch");
    f.Refresh(); std::shared_ptr<HistoryChange> change;
    Check(f.Plan(change) == MMS_OK && !change && f.history.RedoCount() == 1, "empty edit destroyed redo");
    f.Root().camera_distance = -55;
    Check(f.Plan(change) == MMS_OK && change, "prepare memory limit fixture");
    Check(f.history.Configure(SharedHistory::RecordingMode::AllOperations, 8, 1) == MMS_OK, "set history byte budget");
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    Check(f.history.PrepareNative("over budget", change, transaction) == MMS_E_MEMORY && !transaction &&
          f.app->CameraDistance() == -20, "history budget failure changed authoring");
    bool succeeded = false;
    for (int failure = 0; failure < 32; ++failure) {
        Scene next; next.Root().camera_pos.x = 9;
        Check(next.Plan(change) == MMS_OK, "allocation failure plan");
        std::string label = "allocation failure";
        failAfter = failure;
        const auto result = next.history.PrepareNative(std::move(label), change, transaction);
        failAfter = -1;
        if (result == MMS_OK) { transaction.reset(); succeeded = true; break; }
        Check(result == MMS_E_MEMORY && !transaction && next.history.UndoCount() == 0 &&
              next.app->CameraPositionX() == 1, "failed preparation changed source or journal");
    }
    Check(succeeded, "allocation sweep never reached a successful preparation");
}
void RecordingAndGates() {
    for (const auto mode : {SharedHistory::RecordingMode::AllOperations, SharedHistory::RecordingMode::ExplicitOnly})
        for (const auto intent : {SharedHistory::NativeIntent::Adjustment, SharedHistory::NativeIntent::ExplicitCommit}) {
            Scene f; Check(f.history.SetMode(mode) == MMS_OK, "set camera history recording mode");
            f.Root().camera_pos.z = 8;
            std::shared_ptr<HistoryChange> change; Check(f.Plan(change) == MMS_OK && change, "recording-mode camera plan");
            std::unique_ptr<SharedHistory::NativeTransaction> transaction;
            Check(f.history.PrepareNative("legacy camera", change, transaction, intent) == MMS_OK &&
                  f.history.CommitNative(std::move(transaction)) == MMS_OK, "camera intent publication");
            const bool record = mode == SharedHistory::RecordingMode::AllOperations || intent == SharedHistory::NativeIntent::ExplicitCommit;
            Check(f.app->CameraPositionZ() == 8 && f.history.UndoCount() == (record ? 1 : 0),
                  "camera transaction bypassed journal recording policy");
        }
    for (int kind = 0; kind < 3; ++kind) {
        Scene f; f.Root().camera_pos.x = 9;
        if (kind == 0) f.app->sceneRecoveryPending = true;
        if (kind == 1) f.app->state.recordPlaybackStartPending = 1;
        if (kind == 2) f.app->state.accessoryEditDialogOpen = 1;
        std::shared_ptr<HistoryChange> change;
        Check(f.Plan(change) == MMS_E_BUSY && !change && f.app->CameraPositionX() == 1, "host edit gate bypassed");
    }
}
void ParentAndPool() {
    Scene f; auto model = std::make_unique<mdl::ModelRecord>(); mdl::BoneRecord bone{};
    model->boneCount = 1; model->boneTable = &bone; model->boneKeys = mdl::BoneKeyPoolCreate(4);
    f.app->ModelSlot(2) = reinterpret_cast<unsigned char*>(model.get());
    f.app->CameraParentModel() = 2; f.app->CameraParentBone() = 0; f.app->state.cameraReferenceMode = 2;
    f.Refresh(); f.Root().camera_pos.x = 9;
    auto transaction = f.Prepare();
    Check(f.history.CommitNative(std::move(transaction)) == MMS_OK && f.history.History(false) == MMS_OK,
          "parented camera publication and undo");
    f.app->CameraParentBone() = 1;
    Check(f.history.History(true) == MMS_E_STALE && f.app->CameraPositionX() == 1,
          "changed attachment accepted old history");
    f.app->CameraParentBone() = 0;
    auto* oldPool = f.app->CameraKeys(); f.app->CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(4);
    Check(f.history.History(true) == MMS_E_STALE && f.app->CameraPositionX() == 1,
          "replaced camera pool accepted old history");
    mdl::KeyPoolDestroy(f.app->CameraKeys()); f.app->CameraKeys() = oldPool;
    Check(f.history.History(true) == MMS_OK, "restored live identity did not permit redo");
    f.history.Reset(); f.app->ModelSlot(2) = nullptr; ForgetSceneObject(model.get());
    mdl::BoneKeyPoolDestroy(model->boneKeys);
}
struct BoneScene : Scene {
    struct Model {
        std::unique_ptr<mdl::ModelRecord> record = std::make_unique<mdl::ModelRecord>();
        mdl::BoneRecord bones[2]{};
        unsigned char dirty[2]{}, selected[2]{};
        Model() {
            record->boneTable = bones; record->boneCount = 2; record->boneKeys = mdl::BoneKeyPoolCreate(4);
            record->bonePhysicsState = dirty; record->boneSelection = selected;
            for (auto& b : bones) { b.parent = -1; b.tailBone = -1; b.rotQuat[3] = 1; }
        }
    };
    Model first, second;
    BoneScene() {
        app->ModelSlot(1) = reinterpret_cast<unsigned char*>(first.record.get());
        app->ModelSlot(2) = reinterpret_cast<unsigned char*>(second.record.get());
        Refresh();
    }
    ~BoneScene() {
        history.Reset();
        for (auto* m : {&first, &second}) { ForgetSceneObject(m->record.get()); mdl::BoneKeyPoolDestroy(m->record->boneKeys); }
        app->ModelSlot(1) = app->ModelSlot(2) = nullptr;
    }
    mmp::MMDModelData& ModelAt(unsigned slot) { return *Root().model_data[slot]; }
    MmsResult PlanAll(std::shared_ptr<HistoryChange>& change) {
        Capture(); return PlanLegacySceneEdit(*app, history, view, edits, change);
    }
    std::unique_ptr<SharedHistory::NativeTransaction> PrepareAll() {
        std::shared_ptr<HistoryChange> change; const auto planned = PlanAll(change);
        if (planned) std::cerr << "bone plan result " << planned << " source matches "
            << view->BoneSourceCurrent(1, *first.record, mdl::BoneKeyPoolIdentity(first.record->boneKeys)) << " "
            << view->BoneSourceCurrent(2, *second.record, mdl::BoneKeyPoolIdentity(second.record->boneKeys)) << '\n';
        Check(planned == MMS_OK && change, "plan mixed bone edit");
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        const auto result = history.PrepareNative("legacy scene pose", change, transaction);
        if (result) std::cerr << "bone preparation result " << result << '\n';
        Check(result == MMS_OK, "prepare mixed bone transaction");
        return transaction;
    }
    void EditAll() {
        Root().camera_pos.x = 19;
        ModelAt(1).bone_current_data[0].keyframe_position.x = 7;
        ModelAt(1).bone_current_data[1].keyframe_rotation.y = .25f;
        ModelAt(2).bone_current_data[1].keyframe_position.z = 11;
        ModelAt(2).bone_edited[1] = 1;
    }
    bool Unchanged() const {
        return app->CameraPositionX() == 1 && first.bones[0].trans[0] == 0 && first.bones[1].rotQuat[1] == 0 &&
            second.bones[1].trans[2] == 0 && second.dirty[1] == 0 && history.UndoCount() == 0;
    }
};
#include "legacy_scene_session_checks.inc"
#include "legacy_morph_history_checks.inc"
#include "legacy_light_history_checks.inc"
#include "negative_bound_drag_checks.inc"
void AppendBoneKeysTogether() {
    BoneScene f;
    auto& model = *f.first.record;
    f.first.bones[0].slotIndex = -1;
    model.searchCursor = 2;
    model.boneKeys[0].rotation[3] = 1;
    model.boneKeys[1].rotation[3] = 1;
    const auto head = model.boneKeys[0];
    const auto link = [](mdl::BoneKey key, unsigned frame, unsigned previous, unsigned next) {
        key.frame = frame; key.previous = previous; key.next = next;
        return key;
    };
    auto first = link(head, 9, 0, 3);
    auto second = link(head, 18, 2, 0);
    first.position[0] = 1;
    second.position[0] = 2;
    second.allocated = 1;
    std::vector<BoneKeyPayloadEdit> edits{{0, head, link(head, 0, head.previous, 2)}, {2, {}, first}, {3, {}, second}};
    std::shared_ptr<HistoryChange> change;
    uint32_t maximum = 0;
    Check(PlanBoneKeyPayload(*f.app, 1, edits, change, maximum) == MMS_OK && change && maximum == 18,
          "plan two appended slots on one track");
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    Check(f.history.PrepareNative("append keys", change, transaction) == MMS_OK, "prepare appended slots");
    Check(f.history.CommitNative(std::move(transaction)) == MMS_OK, "publish appended slots");
    Check(model.maxFrame == 18 && model.searchCursor == 4 && model.boneKeys[0].next == 2 &&
          model.boneKeys[2].next == 3 && model.boneKeys[3].previous == 2 && model.boneKeys[3].allocated,
          "publish links, maximum, free cursor and selection");
    Check(f.history.History(false) == MMS_OK && !model.maxFrame && model.searchCursor == 2 &&
          !model.boneKeys[0].next && !model.boneKeys[2].frame && !model.boneKeys[3].frame &&
          !model.boneKeys[3].allocated, "undo appended slots and metadata");
    Check(f.history.History(true) == MMS_OK && model.maxFrame == 18 &&
          model.boneKeys[2].frame == 9 && model.boneKeys[3].frame == 18, "redo appended slots");
    std::cout << "PASS two appended bone keys, metadata and undo/redo\n";

    const auto sourceHead = model.boneKeys[0], sourceFirst = model.boneKeys[2], sourceSecond = model.boneKeys[3];
    const auto newHead = link(sourceHead, 0, sourceHead.previous, 3);
    const auto newFirst = link(sourceFirst, 21, 3, 0);
    const auto newSecond = link(sourceSecond, 18, 0, 2);
    edits = {{0, sourceHead, newHead}, {2, sourceFirst, newFirst}, {3, sourceSecond, newSecond}};
    Check(PlanBoneKeyPayload(*f.app, 1, edits, change, maximum) == MMS_OK && change && maximum == 21,
          "plan moving an existing slot across its successor");
    Check(f.history.PrepareNative("reorder keys", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK, "publish reordered slots");
    Check(model.boneKeys[0].next == 3 && model.boneKeys[3].next == 2 &&
          model.boneKeys[2].frame == 21 && model.boneKeys[2].previous == 3 &&
          model.maxFrame == 21 && model.boneKeys[3].allocated, "reorder links and preserve selection");

    edits = {{0, newHead, link(newHead, 0, newHead.previous, 2)},
             {2, newFirst, link(newFirst, 21, 0, 0)}, {3, newSecond, {}}};
    Check(PlanBoneKeyPayload(*f.app, 1, edits, change, maximum) == MMS_OK && change,
          "plan removing an occupied slot");
    Check(f.history.PrepareNative("remove key", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK, "publish removed slot");
    Check(model.boneKeys[0].next == 2 && !model.boneKeys[3].frame && !model.boneKeys[3].allocated &&
          model.searchCursor == 3, "clear occupancy and make the slot reusable");
    Check(f.history.History(false) == MMS_OK && model.boneKeys[0].next == 3 &&
          model.boneKeys[3].frame == 18 && model.boneKeys[3].allocated && model.searchCursor == 4,
          "undo deletion restores its selection and cursor");
    Check(f.history.History(true) == MMS_OK && !model.boneKeys[3].frame && model.searchCursor == 3,
          "redo deletion makes its slot reusable again");
    std::cout << "PASS raw bone key reordering, deletion, selection and cursor\n";

    const auto beforeFlags = model.boneKeys[2];
    auto selected = beforeFlags;
    selected.allocated = 1;
    auto invalid = selected;
    invalid.physicsDisabled = 2;
    Check(PlanBoneKeyPayload(*f.app, 1, {{2, beforeFlags, invalid}}, change, maximum) == MMS_E_ARGUMENT &&
          !change && !model.boneKeys[2].allocated, "reject invalid physics flag together with a valid selection edit");
    Check(PlanBoneKeyPayload(*f.app, 1, {{2, beforeFlags, selected}}, change, maximum) == MMS_OK &&
          change && !maximum && !change->RequiresPhysicsReset(), "plan selection without resampling physics");
    model.boneKeys[2].allocated = 1;
    std::unique_ptr<PreparedHistoryChange> candidate;
    Check(change->Prepare(true, candidate) == MMS_E_STALE && !candidate, "selection source changed before preparation");
    model.boneKeys[2].allocated = 0;
    Check(f.history.PrepareNative("select key", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK && model.boneKeys[2].allocated == 1 &&
          !f.history.LastPublicationRequiresPhysicsReset(), "publish only the selected key");
    model.boneKeys[1].allocated = 1;
    model.physicsMode ^= 1;
    Check(f.history.History(false) == MMS_OK && !model.boneKeys[2].allocated && model.boneKeys[1].allocated &&
          !f.history.LastPublicationRequiresPhysicsReset(), "undo preserves later selection and ignores model physics mode");
    Check(f.history.History(true) == MMS_OK && model.boneKeys[2].allocated && model.boneKeys[1].allocated,
          "redo restores the authored selection only");

    auto disabled = selected;
    disabled.physicsDisabled = 1;
    Check(PlanBoneKeyPayload(*f.app, 1, {{2, selected, disabled}}, change, maximum) == MMS_OK &&
          change && !maximum && change->RequiresPhysicsReset(), "plan physics without changing key selection");
    model.boneKeys[2].allocated = 0;
    Check(f.history.PrepareNative("disable key physics", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK && model.boneKeys[2].physicsDisabled == 1 &&
          !model.boneKeys[2].allocated && f.history.LastPublicationRequiresPhysicsReset(),
          "physics edit preserves a selection outside its owned bytes");
    Check(f.history.History(false) == MMS_OK && !model.boneKeys[2].physicsDisabled && !model.boneKeys[2].allocated,
          "undo physics independently");
    Check(f.history.History(true) == MMS_OK && model.boneKeys[2].physicsDisabled && !model.boneKeys[2].allocated,
          "redo physics independently");
    std::cout << "PASS raw bone key flag admission, stale rejection and independent history\n";
}
void LiveBoneKeyPhysics() {
    btSphereShape shape(1);
    btRigidBody body(1, nullptr, &shape);
    btRigidBody peer(1, nullptr, &shape);
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    history_physics::Broadphase broadphase(btVector3(-100, -100, -100), btVector3(100, 100, 100), 64);
    btSequentialImpulseConstraintSolver solver;
    DynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    PhysicsScene scene{};
    scene.world = &world;
    world.addRigidBody(&body);
    world.addRigidBody(&peer);
    mdl::RigidRecord rigids[2]{};
    rigids[0].body = &body; rigids[0].boneIndex = 0; rigids[0].mode = 1;
    rigids[1].body = &peer; rigids[1].boneIndex = 1; rigids[1].mode = 1;
    BoneScene f;
    f.app->Physics() = &scene;
    auto& m = *f.first.record;
    m.scenePtr = &scene;
    m.rigidTable = rigids; m.rigidCount = 2;
    m.searchCursor = 3; m.maxFrame = 30;
    auto& bone = f.first.bones[0];
    bone.type = mdl::BoneType::RotateMove;
    bone.slotIndex = -1;
    bone.hasRigidBody = 1;
    bone.rigidIdx = 0;
    bone.ikBackup[0] = 2.0f;
    bone.ikBackup[6] = 1.0f;
    auto& head = m.boneKeys[0];
    head = {};
    head.rotation[3] = 1;
    head.next = 2;
    auto& ending = m.boneKeys[2];
    ending = {};
    ending.frame = 30;
    ending.rotation[3] = 1;
    ending.position[0] = 8;
    m.boneKeys[1].rotation[3] = 1;
    for (unsigned lane = 0; lane < 4; ++lane) {
        ending.interpolation[lane] = ending.interpolation[lane + 4] = 20;
        ending.interpolation[lane + 8] = ending.interpolation[lane + 12] = 107;
    }
    auto disabled = ending; disabled.physicsDisabled = 1;
    std::shared_ptr<HistoryChange> change;
    std::unique_ptr<PreparedHistoryChange> staged;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    uint32_t max = 0;
    const auto plan = [&] {
        const auto result = PlanBoneKeyPayload(*f.app, 1, {{2, ending, disabled}}, change, max);
        if (result) std::cerr << "rigid key plan result " << result << '\n';
        return result == MMS_OK && change;
    };
    const auto prepare = [&] {
        const auto result = change->Prepare(true, staged);
        if (result) std::cerr << "rigid key preparation result " << result << '\n';
        return result == MMS_OK && staged && staged->IsCurrent();
    };
    const auto apply = [&] {
        return f.history.PrepareNative("change rigid key", change, transaction) == MMS_OK &&
            f.history.CommitNative(std::move(transaction)) == MMS_OK;
    };
    f.app->PlaybackPhysicsMode() = 2;
    f.app->CurrentFrame() = 30;
    Check(plan() && prepare(), "prepare exact rigid switch");
    rigids[0].body = &peer;
    Check(!staged->IsCurrent() && !body.isKinematicObject() && !ending.physicsDisabled, "reject body replacement before publishing");
    rigids[0].body = &body;
    staged.reset();
    Check(apply() && ending.physicsDisabled && bone.physicsDisabled && body.isKinematicObject() &&
          !rigids[0].mode && !peer.isKinematicObject() && rigids[1].mode == 1 && bone.trans[0] == 8,
          "mode 2 switches the registered rigid body and samples the exact pose");
    Check(f.history.History(false) == MMS_OK && !ending.physicsDisabled && !bone.physicsDisabled &&
          !body.isKinematicObject() && rigids[0].mode == 1, "mode 2 undo restores the dynamic body");
    Check(f.history.History(true) == MMS_OK && ending.physicsDisabled && body.isKinematicObject(),
          "mode 2 redo restores the kinematic body");
    Check(f.history.History(false) == MMS_OK, "reset the track for mode 3");

    f.app->PlaybackPhysicsMode() = 3;
    f.app->CurrentFrame() = 15;
    Check(plan() && prepare(), "prepare the newly armed interpolation");
    bone.ikBackup[0] = 3;
    Check(!staged->IsCurrent() && !body.isKinematicObject() && !ending.physicsDisabled, "reject changed physics backup");
    staged.reset();
    Check(apply() && ending.physicsDisabled && bone.physicsDisabled && body.isKinematicObject() &&
          bone.rigidIdx == 0 && bone.ikWorkingPos[0] == 3 && std::abs(bone.trans[0] - 5.5f) < 1e-4f,
          "mode 3 arms from the current physics backup even if the old arm frame matches");
    Check(f.history.History(false) == MMS_OK && !bone.physicsDisabled && !ending.physicsDisabled &&
          !body.isKinematicObject() && std::abs(bone.trans[0] - 4.0f) < 1e-4f, "mode 3 undo leaves the armed segment");
    f.app->CurrentFrame() = 0;
    bone.ikBackup[0] = 6;
    Check(f.history.History(true) == MMS_OK && body.isKinematicObject() &&
          bone.trans[0] == 6 && bone.ikWorkingPos[0] == 6, "mode 3 redo at the first key mirrors the exact backup pose");
    change.reset();
    Check(f.history.Reset() == MMS_OK, "release the rigid history before its world");
    world.removeRigidBody(&peer);
    world.removeRigidBody(&body);
    std::cout << "PASS live raw bone key physics switches, mode-3 arming, stale source and history\n";
}
void BoneRoundTrip() {
    BoneScene f; f.EditAll(); auto transaction = f.PrepareAll();
    Check(f.Unchanged(), "mixed preparation mutated scene");
    std::weak_ptr<LegacySceneMemoryView> weak = f.view;
    f.view.reset(); f.edits.reset();
    failAfter = 0; const auto result = f.history.CommitNative(std::move(transaction)); failAfter = -1;
    Check(result == MMS_OK && weak.expired() && f.history.UndoCount() == 1 && f.history.LastPublicationRequiresPhysicsReset(),
          "mixed publication allocated, split journal or retained private projection");
    Check(f.app->CameraPositionX() == 19 && f.first.bones[0].trans[0] == 7 && f.first.dirty[0] == 0 &&
          f.first.bones[1].rotQuat[1] == .25f && f.first.bones[1].rotQuat[3] == 1 && f.first.dirty[1] == 0 &&
          f.second.bones[1].trans[2] == 11 && f.second.dirty[1] == 1, "mixed write normalized rotation or invented dirty flags");
    f.first.bones[0].trans[1] = 91; f.app->CameraPositionY() = 23; f.app->CurrentFrame() = 8;
    // A quaternion is a single authoring value even if only y was edited.
    f.first.bones[1].rotQuat[3] = .5f;
    for (bool redo : {false, true, false, true}) {
        Check(f.history.History(redo) == MMS_OK, "mixed common-journal replay");
        Check(f.app->CameraPositionX() == (redo ? 19 : 1) && f.first.bones[0].trans[0] == (redo ? 7 : 0) &&
              f.first.bones[1].rotQuat[1] == (redo ? .25f : 0) && f.first.bones[1].rotQuat[3] == 1 &&
              f.second.bones[1].trans[2] == (redo ? 11 : 0) && f.second.dirty[1] == (redo ? 1 : 0) &&
              f.first.bones[0].trans[1] == 91 && f.app->CameraPositionY() == 23 && f.app->CurrentFrame() == 8,
              "mixed replay lost unrelated component, dirty semantics or playhead");
    }
}
void BoneRejection() {
    for (int kind = 0; kind < 9; ++kind) {
        BoneScene f; f.EditAll();
        if (kind == 0) f.ModelAt(2).bone_current_data[0].position.x = 42;
        if (kind == 1) f.ModelAt(2).bone_selected[0] = 1;
        if (kind == 2) f.ModelAt(1).bone_current_data[0].keyframe_position.y = std::numeric_limits<float>::infinity();
        if (kind == 3) f.second.bones[0].parent = 1;
        if (kind == 4) f.second.record->physicsMode = 1;
        if (kind == 5) f.second.dirty[0] = 1;
        if (kind == 6) f.Root().now_frame = 6;
        if (kind == 7) f.ModelAt(1).bone_current_data[0].name_utf16 = reinterpret_cast<wchar_t*>(UINT_PTR{1});
        if (kind == 8) { f.app->ModelSlot(3) = f.app->ModelSlot(1); }
        std::shared_ptr<HistoryChange> change;
        const auto result = f.PlanAll(change);
        const auto expected = kind == 2 ? MMS_E_ARGUMENT : kind >= 3 && kind <= 5 ? MMS_E_STALE : MMS_E_UNSUPPORTED;
        Check(result == expected && !change && f.Unchanged(), "invalid mixed edit was partially planned or published");
        f.app->ModelSlot(3) = nullptr;
    }
    for (int kind = 0; kind < 8; ++kind) {
        BoneScene f; f.EditAll(); auto transaction = f.PrepareAll();
        if (kind == 0) f.second.bones[0].parent = 1;
        if (kind == 1) f.second.record->physicsMode = 2;
        if (kind == 2) f.first.bones[0].trans[1] = 9;
        if (kind == 3) f.ModelAt(2).bone_edited[0] = 1;
        if (kind == 4) f.view->DiscardChanges();
        if (kind == 5) f.app->AdvanceSceneGeneration();
        if (kind == 6) f.app->CurrentFrame() = 1;
        mdl::BoneKey* saved = nullptr;
        if (kind == 7) { saved = f.second.record->boneKeys; f.second.record->boneKeys = mdl::BoneKeyPoolCreate(4); }
        const auto result = f.history.CommitNative(std::move(transaction));
        if (saved) { mdl::BoneKeyPoolDestroy(f.second.record->boneKeys); f.second.record->boneKeys = saved; }
        Check(result == MMS_E_STALE && f.Unchanged(), "stale mixed candidate partially published");
    }
    BoneScene alias; alias.first.record->boneSelection = alias.first.dirty; alias.Refresh(); alias.EditAll();
    std::shared_ptr<HistoryChange> change;
    Check(alias.PlanAll(change) == MMS_E_STALE && !change && alias.Unchanged(), "aliased flag array admitted");
}
void BoneBudgetAndReplay() {
    BoneScene f; f.EditAll();
    std::shared_ptr<HistoryChange> change; Check(f.PlanAll(change) == MMS_OK, "mixed budget plan");
    Check(f.history.Configure(SharedHistory::RecordingMode::AllOperations, 8, 1) == MMS_OK, "mixed budget setup");
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    Check(f.history.PrepareNative("mixed over budget", change, transaction) == MMS_E_MEMORY && !transaction && f.Unchanged(),
          "mixed budget failure changed source");
    bool succeeded = false;
    for (int failure = 0; failure < 256; ++failure) {
        BoneScene next; next.EditAll(); Check(next.PlanAll(change) == MMS_OK, "mixed allocation plan");
        std::string label = "mixed allocation failure";
        failAfter = failure; const auto result = next.history.PrepareNative(std::move(label), change, transaction); failAfter = -1;
        Check(next.Unchanged(), "mixed allocation failure changed scene");
        change.reset();
        if (result == MMS_OK) { transaction.reset(); succeeded = true; break; }
        Check(result == MMS_E_MEMORY && !transaction, "mixed allocation failure was not contained");
    }
    Check(succeeded, "mixed allocation sweep never succeeded");
    BoneScene replay; replay.EditAll(); Check(replay.history.CommitNative(replay.PrepareAll()) == MMS_OK, "seed mixed replay");
    replay.second.bones[1].parent = 0;
    Check(replay.history.History(false) == MMS_E_STALE && replay.app->CameraPositionX() == 19 &&
          replay.first.bones[0].trans[0] == 7 && replay.second.bones[1].trans[2] == 11 && replay.history.UndoCount() == 1,
          "stale bone replay partially undid camera or another model");
    replay.second.bones[1].parent = -1;
    Check(replay.history.History(false) == MMS_OK, "restored structure did not allow mixed undo");
    replay.Refresh(); Check(replay.PlanAll(change) == MMS_OK && !change && replay.history.RedoCount() == 1, "mixed no-op destroyed redo");
    replay.ModelAt(1).bone_edited[0] = 1;
    Check(replay.history.CommitNative(replay.PrepareAll()) == MMS_OK && replay.first.dirty[0] == 1 &&
          replay.first.bones[0].trans[0] == 0 && replay.history.History(false) == MMS_OK && replay.first.dirty[0] == 0,
          "explicit dirty-only edit did not round trip");
}
void BoneOwnershipAndPolicy() {
    for (auto mode : {SharedHistory::RecordingMode::AllOperations, SharedHistory::RecordingMode::ExplicitOnly})
        for (auto intent : {SharedHistory::NativeIntent::Adjustment, SharedHistory::NativeIntent::ExplicitCommit}) {
            BoneScene f; Check(f.history.SetMode(mode) == MMS_OK, "bone recording policy setup");
            // A valid pose allocation need not have an editable flag array.
            f.first.record->bonePhysicsState = nullptr; f.Refresh();
            f.ModelAt(1).bone_current_data[0].keyframe_position.z = 6;
            std::shared_ptr<HistoryChange> change; Check(f.PlanAll(change) == MMS_OK && change, "pose without flag allocation");
            std::unique_ptr<SharedHistory::NativeTransaction> transaction;
            Check(f.history.PrepareNative("bone policy", change, transaction, intent) == MMS_OK &&
                  f.history.CommitNative(std::move(transaction)) == MMS_OK && f.first.bones[0].trans[2] == 6,
                  "bone recording policy publication");
            Check(f.history.UndoCount() == (mode == SharedHistory::RecordingMode::AllOperations ||
                  intent == SharedHistory::NativeIntent::ExplicitCommit ? 1 : 0), "bone recording policy bypass");
        }
    BoneScene f; f.EditAll(); f.Capture();
    std::shared_ptr<HistoryChange> change; MmsResult result = MMS_OK;
    std::thread worker([&] { result = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change); });
    worker.join(); Check(result == MMS_E_THREAD && !change && f.Unchanged(), "bone foreign thread admission");
    auto* old = f.first.record->boneKeys; f.first.record->boneKeys = mdl::BoneKeyPoolCreate(4);
    Check(f.PlanAll(change) == MMS_E_STALE && !change && f.Unchanged(), "bone pool replaced since snapshot admitted");
    mdl::BoneKeyPoolDestroy(f.first.record->boneKeys); f.first.record->boneKeys = old;
    Check(f.PlanAll(change) == MMS_OK && change, "bone frozen evidence fixture");
    f.edits.reset();
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    Check(f.history.PrepareNative("expired bone edit", change, transaction) == MMS_E_STALE && !transaction && f.Unchanged(),
          "bone planner retained full snapshot or accepted expired evidence");
    change.reset();
}
void ReferenceBoneDll(const wchar_t* path) {
    BoneScene f;
    struct Module { HMODULE handle; ~Module() { if (handle) FreeLibrary(handle); } } module{LoadLibraryW(path)};
    Check(module.handle != nullptr, "load reference bone DLL");
    const auto write = reinterpret_cast<bool(*)(unsigned, unsigned, const float*, int)>(GetProcAddress(module.handle, "ReferenceWriteBone"));
    const auto read = reinterpret_cast<bool(*)(unsigned, unsigned, float*, int*)>(GetProcAddress(module.handle, "ReferenceReadBone"));
    const auto camera = reinterpret_cast<bool(*)(const float*)>(GetProcAddress(module.handle, "ReferenceWriteCamera"));
    Check(write && read && camera, "reference bone exports missing");
    LegacyMainDataBinding binding(module.handle); binding.Publish(f.view->Root());
    const float desired[7]{3, 4, 5, .1f, .2f, .3f, .9f};
    const float cameraValues[7]{11, 12, 13, .6f, .7f, .8f, -57.1f};
    float initial[7]{}, actual[7]{}; int dirty = -1;
    Check(read(1, 0, initial, &dirty) && dirty == 0 && write(1, 0, desired, -1) && write(2, 1, desired, 1) &&
          camera(cameraValues) && f.Unchanged(), "reference DLL pose escaped private view");
    Check(f.history.CommitNative(f.PrepareAll()) == MMS_OK && f.history.UndoCount() == 1, "reference mixed edit publication");
    for (int step = 0; step < 3; ++step) {
        if (step) Check(f.history.History(step == 2) == MMS_OK, "reference bone replay");
        f.Refresh();
        const auto* expected = step == 1 ? initial : desired;
        Check(read(1, 0, actual, &dirty) && !std::memcmp(actual, expected, sizeof(actual)) && dirty == 0,
              "reference readback changed untouched dirty flag");
        Check(read(2, 1, actual, &dirty) && !std::memcmp(actual, expected, sizeof(actual)) && dirty == (step == 1 ? 0 : 1),
              "reference readback missed second model or explicit dirty flag");
    }
    Check(binding.Unbind(), "reference bone DLL unbind");
}
void ReferenceDll(const wchar_t* path) {
    Scene f;
    struct Module {
        HMODULE handle;
        explicit Module(const wchar_t* path) : handle(LoadLibraryW(path)) { Check(handle != nullptr, "load reference getter DLL"); }
        ~Module() { FreeLibrary(handle); }
    } module(path);
    const auto write = reinterpret_cast<bool(*)(const float*)>(GetProcAddress(module.handle, "ReferenceWriteCamera"));
    const auto read = reinterpret_cast<bool(*)(float*)>(GetProcAddress(module.handle, "ReferenceReadCamera"));
    Check(write && read, "reference camera exports missing");
    LegacyMainDataBinding binding(module.handle);
    binding.Publish(f.view->Root());
    const float desired[7]{11, 12, 13, .6f, .7f, .8f, -57.1f};
    float original[7]{}, actual[7]{};
    Check(read(original) && write(desired) && read(actual) && !std::memcmp(actual, desired, sizeof(actual)) &&
          f.app->CameraPositionX() == 1, "reference DLL write did not stay private before publication");
    Check(f.history.CommitNative(f.Prepare()) == MMS_OK, "reference DLL edit did not reach common history");
    f.Refresh();
    Check(read(actual) && !std::memcmp(actual, desired, sizeof(actual)), "reference DLL did not read committed host projection");
    Check(f.history.History(false) == MMS_OK, "reference DLL edit undo");
    f.Refresh();
    Check(read(actual) && !std::memcmp(actual, original, sizeof(actual)), "reference DLL did not read restored camera");
    Check(f.history.History(true) == MMS_OK, "reference DLL edit redo");
    f.Refresh();
    Check(read(actual) && !std::memcmp(actual, desired, sizeof(actual)), "reference DLL did not read redone camera");
    Check(binding.Unbind(), "reference camera DLL import was not restored");
}
}
int wmain(int argc, wchar_t** argv) {
    try { RoundTrip(); Rejection(); EmptyAndBudget(); RecordingAndGates(); ParentAndPool();
        Check(argc == 3, "optimized and unoptimized reference DLL paths required");
        BoneRoundTrip(); BoneRejection(); BoneBudgetAndReplay(); BoneOwnershipAndPolicy();
        AppendBoneKeysTogether();
        LiveBoneKeyPhysics();
        MorphHistory(); MorphRejection();
        LightHistory(); LightRejection();
        NegativeBoundDragChecks();
        ReferenceDll(argv[1]); ReferenceDll(argv[2]); ReferenceBoneDll(argv[1]); ReferenceBoneDll(argv[2]);
        SessionDll(argv[1], argv[2]); SessionCancellation(); SessionFailureRecovery(); SessionMeshes(argv[1]); SessionMeshes(argv[2]);
        std::cout << "PASS legacy camera and multi-model bone history: real reference projection, atomic prepare/publish, undo/redo, whole-edit rejection and stale ownership\n";
        return 0;
    } catch (const std::exception& e) { failAfter = -1; std::cerr << e.what() << '\n'; return 1; }
}
