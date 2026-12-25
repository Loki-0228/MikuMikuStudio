#include "mikumikustudio/negative_frames.hpp"
#include "../src/animation/negative_copy_source.hpp"
#include "../src/animation/negative_retime_authoring.hpp"
#include "../src/animation/native_camera_sampling.hpp"
#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "legacy_scene_history.hpp"
#include "legacy_nav_writeback.hpp"
#include "native_global_commands.hpp"
#include "native_physics_mode.hpp"
#include "legacy_pose_projection.hpp"
#include "local_pose_host.hpp"
#include "legacy_bone_key_projection.hpp"
#include "scene_edit_source.hpp"
#include "legacy_scene_session.hpp"
#include "legacy_model_marks_fixture.hpp"
#include "legacy_accessory_mesh.hpp"
#include "native_history_commands.hpp"
#include "scene_history.hpp"
#include "native_bone_registration.hpp"
#include "native_morph_keys.hpp"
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
#include <filesystem>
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
static_assert(offsetof(Reference, output_width) == 0xA18F8);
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
        caps.shadow = mdl::KeyPoolCapacity(app->ShadowKeys());
        caps.gravity = mdl::KeyPoolCapacity(app->GravityKeys());
        for (unsigned i = 0; i < 255; ++i)
            caps.accessories[i] = mdl::KeyPoolCapacity(app->AccessoryKeys(int(i)));
        caps.lightIdentity = mdl::KeyPoolIdentity(app->LightKeys());
        caps.mirrors.aviOutputPath = app->AviOutputPath();
        caps.mirrors.captureSavePath = app->CaptureSavePath();
        caps.mirrors.pathWorkspace = &app->PathWorkspace();
        caps.mirrors.lightViewProjection = &app->LightViewProjection();
        caps.mirrors.worldViewProjection = &app->WorldViewProjection();
        caps.mirrors.savedPlacement = &app->SavedPlacement();
        caps.mirrors.viewRotationTransform = &app->ViewRotationTransform();
        caps.mirrors.timelineRange[0] = app->TimelineRangeFirstOffset();
        caps.mirrors.timelineRange[1] = app->TimelineRangeFirstBase();
        caps.mirrors.timelineRange[2] = app->TimelineRangeLastOffset();
        caps.mirrors.timelineRange[3] = app->TimelineRangeLastBase();
        caps.mirrors.accessoryApplyGate = app->AccessoryApplyGate();
        caps.mirrors.frameRangeStartFrame = app->FrameRangeStartFrame();
        caps.mirrors.morphFrameShift = app->MorphFrameShift();
        caps.mirrors.blinkStartFrame = app->BlinkStartFrame();
        caps.mirrors.blinkEndFrame = app->BlinkEndFrame();
        for (int i = 0; i < 7; ++i) caps.mirrors.rotationDialogTemp[i] = app->RotationDialogTemp(i);
        for (int i = 0; i < 3; ++i) caps.mirrors.modelEdgeComboCursor[i] = app->ModelEdgeComboCursor(i);
        caps.mirrors.aviCodecSelection = app->AviCodecSelection();
        for (unsigned i = 0; i < kModelSlotCount; ++i) if (auto* m = mdl::Mdl(app->ModelSlot(i)))
            caps.models[i] = {mdl::BoneKeyCapacity(*m), mdl::MorphKeyCapacity(*m), mdl::KeyPoolCapacity(m->displayKeys), mdl::BoneKeyPoolIdentity(m->boneKeys), mdl::MorphKeyPoolIdentity(m->morphKeys)};
        const auto revision = app->SceneRevision();
        view->Refresh(std::make_unique<LegacySceneMemory>(app->state,
            legacy_test::ModelMarks{app->state, revision, SceneObjectIdentity}.Bind(caps), app->SceneGeneration(), revision, geometry, &app->SceneLight()));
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
void RejectPreviewPoolWrites() {
    Scene f;
    auto* keys = f.app->CameraKeys();
    keys[0].next = 1;
    keys[1].frame = 4;
    keys[1].selected = 1;
    LegacyMemoryCapacities caps;
    caps.camera = mdl::KeyPoolCapacity(keys);
    const MmsTimelineApiV1 reader{{sizeof(reader), 1, 0}, nullptr,
        [](void*, MmsTimelineViewV1* view, MmsTimelineKeyV1* out, uint32_t capacity) -> MmsResult {
            if (!out || capacity < 2) return MMS_E_ARGUMENT;
            *view = {{sizeof(*view), 1, 0}, 0, 2, 10, UINT32_MAX, MMS_TIMELINE_DRAG_EXISTING, 2};
            out[0] = {MMS_TIMELINE_CAMERA, UINT32_MAX, 0, 0, 0, 0};
            out[1] = {MMS_TIMELINE_CAMERA, UINT32_MAX, 1, 4, 0, MMS_TIMELINE_SELECTED};
            return MMS_OK;
        },
        [](void*, MmsAccessoryTracksV1* out, MmsAccessoryTrackV1*, uint32_t) -> MmsResult {
            *out = {{sizeof(*out), 1, 0}, 0, UINT32_MAX};
            return MMS_OK;
        },
        [](void*, MmsModelTracksV1*, MmsModelTrackV1*, uint32_t, MmsModelTimelineKeyV1*, uint32_t) -> MmsResult {
            return MMS_E_NOT_FOUND;
        },
        [](void*, MmsModelTrackLabelsV1*, MmsModelTrackLabelV1*, uint32_t, char*, uint32_t) -> MmsResult {
            return MMS_E_STALE;
        }};
    f.view->Refresh(std::make_unique<LegacySceneMemory>(f.app->state, caps, f.app->SceneGeneration(),
        f.app->SceneRevision(), false, &f.app->SceneLight(), false, nullptr, LegacyMmdLayout{}, reader));
    auto& image = f.Root();
    Check(image.hit_camera[6] == 1 && image.camera_key_frame[1].frame_no == 6 &&
          keys[1].frame == 4 && !f.view->HasChanges(), "preview is private and clean");
    image.camera_key_frame[1].frame_no = 7;
    image.camera_pos.x = 9;
    std::shared_ptr<HistoryChange> change;
    Check(f.Plan(change) == MMS_E_BUSY && !change && !f.history.UndoCount() &&
          keys[1].frame == 4 && f.app->CameraPositionX() == 1,
          "a preview key write rejects the entire edit before history admission");
}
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
void BoneKeyPayloadOwnership() {
    BoneScene f;
    auto& model = *f.first.record;
    auto* keys = model.boneKeys;
    for (auto& bone : f.first.bones) bone.slotIndex = -1;
    for (unsigned i = 0; i < 4; ++i) keys[i].rotation[3] = 1;
    model.searchCursor = 4;
    model.maxFrame = 18;
    keys[2].frame = 9;
    keys[2].next = 3;
    keys[3].previous = 2;
    keys[3].frame = 18;
    const auto transfer = [&](unsigned bone) {
        keys[0].next = bone == 0 ? 2 : 0;
        keys[1].next = bone == 1 ? 2 : 0;
        keys[2].previous = bone;
    };
    transfer(0);
    const auto tail = keys[3];
    auto selected = tail;
    selected.allocated = 1;
    std::shared_ptr<HistoryChange> change;
    std::unique_ptr<PreparedHistoryChange> candidate;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    uint32_t maximum = 0;
    const auto plan = [&](const std::vector<BoneKeyPayloadEdit>& edits) {
        return PlanBoneKeyPayload(*f.app, 1, edits, change, maximum);
    };
    const std::vector<BoneKeyPayloadEdit> select{{3, tail, selected, 0}};
    transfer(1);
    Check(plan(select) == MMS_E_STALE && !change && !maximum && !keys[3].allocated,
          "unchanged bytes on a different bone admitted at planning");
    transfer(0);
    Check(plan({{3, {}, selected, 0, true}}) == MMS_E_STALE && !change,
          "insertion cannot replace an occupied slot");
    Check(plan({{3, tail, {}, 0}}) == MMS_E_ARGUMENT && !change,
          "replacement without a frame cannot imply removal");
    Check(plan({{3, tail, selected, 0, false, true}}) == MMS_E_ARGUMENT && !change,
          "removal cannot carry a replacement");
    Check(plan(select) == MMS_OK && change, "plan tail selection by bone");
    transfer(1);
    Check(change->Prepare(true, candidate) == MMS_E_STALE && !candidate, "track changed before preparation");
    transfer(0);
    Check(change->Prepare(true, candidate) == MMS_OK && candidate, "prepare tail selection");
    transfer(1);
    Check(!candidate->IsCurrent(), "prepared selection missed a transfer of its entire suffix");
    candidate.reset();
    transfer(0);
    keys[1].position[0] = 4;
    Check(f.history.PrepareNative("select bone tail", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK && keys[3].allocated,
          "unrelated bone payload blocked an independent selection");
    transfer(1);
    Check(f.history.History(false) == MMS_E_STALE && keys[3].allocated && f.history.UndoCount() == 1,
          "undo changed the new owner of a byte-identical key");
    transfer(0);
    keys[1].position[0] = 7;
    Check(f.history.History(false) == MMS_OK && !keys[3].allocated && keys[1].position[0] == 7,
          "restored owner did not permit selection undo");
    transfer(1);
    Check(f.history.History(true) == MMS_E_STALE && !keys[3].allocated && f.history.RedoCount() == 1,
          "redo changed the new owner of a byte-identical key");
    transfer(0);
    Check(f.history.History(true) == MMS_OK && keys[3].allocated, "restored owner did not permit redo");
    Check(plan({{3, tail, tail, 0}}) == MMS_OK && !change && keys[3].allocated,
          "an unrelated selection change turned an unchanged key into a new edit");

    const auto previous = keys[2];
    auto shorter = previous;
    shorter.next = 0;
    const std::vector<BoneKeyPayloadEdit> remove{{2, previous, shorter, 0}, {3, selected, {}, 0, false, true}};
    keys[3].allocated = 0;
    Check(plan(remove) == MMS_E_STALE && !change, "deletion ignored a stale selection at planning");
    keys[3].allocated = 1;
    Check(plan(remove) == MMS_OK && change, "plan explicit removal");
    keys[3].allocated = 0;
    Check(change->Prepare(true, candidate) == MMS_E_STALE && !candidate, "deletion lost a later selection");
    keys[3].allocated = 1;
    Check(f.history.PrepareNative("remove bone tail", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK && !keys[3].frame && !keys[3].allocated &&
          f.history.History(false) == MMS_OK && keys[3].frame == 18 && keys[3].allocated &&
          f.history.History(true) == MMS_OK && !keys[3].frame && !keys[3].allocated,
          "deletion must round-trip the selection with its slot");
    keys[3] = tail;
    Check(plan({{2, shorter, previous, 0}}) == MMS_E_UNSUPPORTED && !change && !keys[2].next,
          "a link cannot resurrect unrequested bytes from a detached slot");
    keys[3] = {};
    Check(plan({{3, {}, selected, 0}}) == MMS_E_STALE && !change,
          "a replacement must not implicitly allocate a vacant slot");
    Check(plan({{2, shorter, previous, 0}, {3, {}, selected, 1, true}}) == MMS_E_ARGUMENT && !change,
          "inserted slot reached from a different root");
    Check(plan({{2, shorter, previous, 0}, {3, {}, selected, 0, true}}) == MMS_OK && change,
          "plan explicit insertion");
    keys[3].allocated = 1;
    Check(change->Prepare(true, candidate) == MMS_E_STALE && !candidate, "insertion ignored a newly marked slot");
    keys[3].allocated = 0;
    Check(f.history.PrepareNative("insert bone tail", change, transaction) == MMS_OK &&
          f.history.CommitNative(std::move(transaction)) == MMS_OK && keys[3].frame == 18 && keys[3].allocated &&
          f.history.History(false) == MMS_OK && !keys[3].frame && !keys[3].allocated &&
          f.history.History(true) == MMS_OK && keys[3].frame == 18 && keys[3].allocated,
          "insertion must round-trip the selection with its slot");
    std::cout << "PASS bone key owner, insertion and removal guards across preparation and replay\n";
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
        if (result != expected) std::cerr << "mixed rejection " << kind << ": expected " << expected << ", got " << result << '\n';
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
void BoneFlagOverlap() {
    // Only the second model is edited. Either of the first model's arrays
    // can overlap the written byte without sharing the same start address.
    for (bool dirty : {false, true}) for (unsigned index : {0u, 1u}) {
        unsigned char bytes[6]{};
        BoneScene f;
        auto& other = dirty ? f.first.record->bonePhysicsState : f.first.record->boneSelection;
        auto* const overlap = bytes + (index ? 3 : 1);
        auto* const adjacent = bytes + (index ? 4 : 0);
        f.second.record->bonePhysicsState = bytes + 2;
        const auto edit = [&] {
            f.Refresh();
            f.Root().camera_pos.x = 19;
            f.ModelAt(2).bone_edited[index] = 1;
        };
        other = overlap;
        edit();
        std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) == MMS_E_STALE && !change && f.Unchanged() && !other[1 - index],
              "planned a write into another model's bone flags");
        other = adjacent;
        edit();
        auto pending = f.PrepareAll();
        other = overlap;
        Check(f.history.CommitNative(std::move(pending)) == MMS_E_STALE && f.Unchanged() && !other[1 - index],
              "new flag overlap at commit partially published a mixed edit");
        other = adjacent;
        Check(f.history.CommitNative(f.PrepareAll()) == MMS_OK && bytes[2 + index] == 1 &&
              !other[0] && !other[1], "adjacent flag ranges should remain writable");
        for (bool redo : {false, true}) {
            other = overlap;
            Check(f.history.History(redo) == MMS_E_STALE && other[1 - index] == !redo &&
                  f.app->CameraPositionX() == (redo ? 1 : 19) &&
                  f.history.UndoCount() == !redo && f.history.RedoCount() == redo,
                  "replay through another model's bone flags changed marks, camera or journal");
            other = adjacent;
            Check(f.history.History(redo) == MMS_OK && bytes[2 + index] == redo && !other[0] && !other[1] &&
                  f.app->CameraPositionX() == (redo ? 19 : 1),
                  "restoring separate flag ranges did not permit replay");
        }
    }
}
void ProjectedBoneEdits() {
    {
        BoneScene f;
        f.first.dirty[0] = 0x41;
        f.Refresh();
        f.ModelAt(1).bone_edited[1] = 1;
        Check(f.history.CommitNative(f.PrepareAll()) == MMS_OK && f.first.dirty[0] == 0x41 && f.first.dirty[1] == 1,
              "preserve an adjacent raw edit byte");
        f.Refresh();
        f.ModelAt(1).bone_edited[0] = 0;
        Check(f.history.CommitNative(f.PrepareAll()) == MMS_OK && !f.first.dirty[0] &&
              f.history.History(false) == MMS_OK && f.first.dirty[0] == 0x41 && f.first.dirty[1] == 1 &&
              f.history.History(true) == MMS_OK && !f.first.dirty[0],
              "undo must restore the original byte instead of a normalized boolean");
    }
    {
        BoneScene f;
        f.EditAll();
        f.ModelAt(1).bone_edited[0] = 2;
        std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) == MMS_E_ARGUMENT && !change && f.Unchanged(),
              "a new non-boolean edit flag rejects the whole transaction");
    }
    {
        BoneScene f;
        f.ModelAt(1).bone_edited[1] = 1;
        const auto old = SceneObjectIdentity(f.first.record.get());
        ForgetSceneObject(f.first.record.get());
        const auto next = SceneObjectIdentity(f.first.record.get());
        std::shared_ptr<HistoryChange> change;
        Check(std::memcmp(&old,&next,sizeof(old)) && f.PlanAll(change) == MMS_E_STALE &&
              !change && !f.first.dirty[1] && f.Unchanged(),"an address reused by another object is not the edit owner");
    }
    std::cout << "PASS bone edit flag identity, admission and exact undo\n";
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

void GlobalKeyPoolHistory() {
    Scene f;
    f.app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
    f.app->ShadowKeys() = mdl::KeyPoolCreate<mdl::SelfShadowKey>(4);
    f.app->GravityKeys() = mdl::KeyPoolCreate<mdl::GravityKey>(4);
    struct PoolGuard {
        MMDApp* app;
        SharedHistory* history;
        ~PoolGuard() {
            history->Reset();
            mdl::KeyPoolDestroy(app->LightKeys()); app->LightKeys() = nullptr;
            mdl::KeyPoolDestroy(app->ShadowKeys()); app->ShadowKeys() = nullptr;
            mdl::KeyPoolDestroy(app->GravityKeys()); app->GravityKeys() = nullptr;
        }
    } guard{f.app.get(), &f.history};

    // Seed initial key 0 on all three pools.
    auto& l0 = f.app->LightKeys()[0];
    l0.frame = 0; l0.previous = 0; l0.next = 0;
    l0.direction[0] = -0.5f; l0.direction[1] = -1.0f; l0.direction[2] = 0.5f;
    l0.color[0] = 0.6f; l0.color[1] = 0.6f; l0.color[2] = 0.6f;

    auto& s0 = f.app->ShadowKeys()[0];
    s0.frame = 0; s0.previous = 0; s0.next = 0; s0.mode = 1; s0.distance = 0.01125f;

    auto& g0 = f.app->GravityKeys()[0];
    g0.frame = 0; g0.previous = 0; g0.next = 0;
    g0.acceleration = 9.8f; g0.direction[1] = -1.0f; g0.noise = 0; g0.noiseEnabled = 0;

    f.app->CameraMode() = 1;
    f.app->CurrentFrame() = 15;
    auto refreshGlobal = [&]() { f.Refresh(); };
    auto commitGlobal = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "global key planner returned key change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. LightKeyFrameData: insert key at frame 15, verify live sync, undo, redo.
    refreshGlobal();
    auto& refL = f.Root().light_keyframe_list;
    refL[0].next_id = 1;
    refL[1].frame = 15; refL[1].prev_id = 0; refL[1].next_id = 0;
    refL[1].dir_x = 0.25f; refL[1].dir_y = -0.75f; refL[1].dir_z = 0.5f;
    refL[1].color_r = 0.9f; refL[1].color_g = 0.4f; refL[1].color_b = 0.2f;
    refL[1].selected = 1;
    Check(commitGlobal("light key insert") == MMS_OK &&
          f.app->LightKeys()[0].next == 1 && f.app->LightKeys()[1].frame == 15 &&
          f.app->LightKeys()[1].color[0] == 0.9f && f.app->LightKeys()[1].selected == 1 &&
          f.app->LightDirection()[0] == 0.25f && f.app->LightColor()[0] == 0.9f,
          "LightKeyFrameData insert & live sync");
    Check(f.history.History(false) == MMS_OK && f.app->LightKeys()[0].next == 0 &&
          f.app->LightKeys()[1].frame == 0 && f.app->LightDirection()[0] == -0.5f,
          "LightKeyFrameData undo");
    Check(f.history.History(true) == MMS_OK && f.app->LightKeys()[1].frame == 15 &&
          f.app->LightColor()[0] == 0.9f,
          "LightKeyFrameData redo");

    // 2. ShadowKeyFrameData: insert key at frame 15, verify mode/distance sync, undo, redo.
    refreshGlobal();
    auto& refS = f.Root().shadow_keyframe_list;
    refS[0].next_id = 1;
    refS[1].frame = 15; refS[1].prev_id = 0; refS[1].next_id = 0;
    refS[1].shadow_mode = 2; refS[1].shadow_param = 0.025f; refS[1].selected = 1;
    Check(commitGlobal("shadow key insert") == MMS_OK &&
          f.app->ShadowKeys()[0].next == 1 && f.app->ShadowKeys()[1].frame == 15 &&
          f.app->ShadowKeys()[1].mode == 2 && f.app->ShadowKeys()[1].distance == 0.025f &&
          f.app->ShadowMode() == 2 && f.app->ShadowDistance() == 0.025f,
          "ShadowKeyFrameData insert & live sync");
    Check(f.history.History(false) == MMS_OK && f.app->ShadowKeys()[0].next == 0 &&
          f.app->ShadowMode() == 1 && f.app->ShadowDistance() == 0.01125f,
          "ShadowKeyFrameData undo");
    Check(f.history.History(true) == MMS_OK && f.app->ShadowKeys()[1].frame == 15 &&
          f.app->ShadowMode() == 2,
          "ShadowKeyFrameData redo");

    // 3. GravityKeyFrameData: insert key at frame 15, verify physics-reset flag + live sync, undo, redo.
    refreshGlobal();
    auto& refG = f.Root().gravity_keyframe_list;
    refG[0].next_id = 1;
    refG[1].frame = 15; refG[1].prev_id = 0; refG[1].next_id = 0;
    refG[1].gravity = 19.6f;
    refG[1].dir_x = 0.1f; refG[1].dir_y = -0.9f; refG[1].dir_z = 0.2f;
    refG[1].noise_value = 7; refG[1].noise_enable = 1; refG[1].selected = 1;
    Check(commitGlobal("gravity key insert") == MMS_OK &&
          f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->GravityKeys()[0].next == 1 && f.app->GravityKeys()[1].frame == 15 &&
          f.app->GravityKeys()[1].acceleration == 19.6f && f.app->GravityKeys()[1].noise == 7 &&
          f.app->GravityMagnitude() == 19.6f && f.app->GravityNoise() == 7 &&
          f.app->GravityNoiseModeWord() == 1u,
          "GravityKeyFrameData insert, physics reset & live sync");
    Check(f.history.History(false) == MMS_OK && f.app->GravityKeys()[0].next == 0 &&
          f.app->GravityMagnitude() == 9.8f && f.app->GravityNoise() == 0,
          "GravityKeyFrameData undo");
    Check(f.history.History(true) == MMS_OK && f.app->GravityKeys()[1].frame == 15 &&
          f.app->GravityMagnitude() == 19.6f,
          "GravityKeyFrameData redo");

    // 4. Reject corrupt chains, NaN payloads, invalid shadow mode, and stale pool mutations.
    refreshGlobal();
    f.Root().light_keyframe_list[1].dir_x = std::numeric_limits<float>::quiet_NaN();
    Check(commitGlobal("bad nan light") == MMS_E_ARGUMENT, "reject NaN LightKey");
    refreshGlobal();
    f.Root().shadow_keyframe_list[1].shadow_mode = 9;
    Check(commitGlobal("bad shadow mode") == MMS_E_ARGUMENT, "reject invalid ShadowKey mode");
    refreshGlobal();
    f.Root().gravity_keyframe_list[0].next_id = 1;
    f.Root().gravity_keyframe_list[1].next_id = 1; // cycle
    Check(commitGlobal("cyclic gravity") == MMS_E_ARGUMENT, "reject cyclic GravityKey chain");
    refreshGlobal();
    f.Root().light_keyframe_list[1].color_g = 0.8f;
    f.app->LightKeys()[1].color[1] = 0.1f; // intervening host mutation
    Check(commitGlobal("stale light") == MMS_E_STALE, "reject stale LightKey mutation");
    std::cout << "PASS Round 16C Light/Shadow/Gravity global key pool controlled write-back, undo/redo & rejection\n";
}

void AccessoryKeyPoolHistory() {
    Scene f;
    auto acc = std::make_unique<mdl::AccessoryRecord>();
    acc->scale = 1.0f; acc->opacity = 1.0f; acc->visible = 1; acc->shadowEnabled = 1;
    acc->parentModel = -1; acc->parentBone = -1;
    f.app->state.objectSlots[2] = acc.get();
    f.app->AccessoryKeys(2) = mdl::KeyPoolCreate<mdl::AccessoryKey>(4);
    struct AccGuard {
        MMDApp* app;
        SharedHistory* history;
        ~AccGuard() {
            history->Reset();
            mdl::KeyPoolDestroy(app->AccessoryKeys(2));
            app->AccessoryKeys(2) = nullptr;
            app->state.objectSlots[2] = nullptr;
        }
    } guard{f.app.get(), &f.history};

    auto& a0 = f.app->AccessoryKeys(2)[0];
    a0.frame = 0; a0.previous = 0; a0.next = 0;
    a0.visible = 1; a0.shadowEnabled = 1; a0.parentModel = -1; a0.parentBone = -1;
    a0.scale = 1.0f; a0.opacity = 1.0f;

    f.app->CameraMode() = 1;
    f.app->CurrentFrame() = 24;
    auto commitAcc = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "accessory key planner returned key change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Insert key at frame 24 across all 16 AccessoryKeyFrameData fields, verify live sync, undo, redo.
    f.Refresh();
    auto* refA = f.Root().accessory_keyframe_lists[2];
    Check(refA != nullptr, "accessory_keyframe_lists[2] projected");
    refA[0].next_id = 1;
    refA[1].frame = 24; refA[1].prev_id = 0; refA[1].next_id = 0;
    refA[1].display = true; refA[1].shadow = false;
    refA[1].model_index = 1; refA[1].bone_index = 5;
    refA[1].selected = true;
    refA[1].pos_x = 1.5f; refA[1].pos_y = 2.5f; refA[1].pos_z = -3.5f;
    refA[1].rot_x = 0.1f; refA[1].rot_y = 0.2f; refA[1].rot_z = 0.3f;
    refA[1].scale = 2.25f; refA[1].transparency = 0.65f;
    Check(commitAcc("acc key insert") == MMS_OK &&
          f.app->AccessoryKeys(2)[0].next == 1 && f.app->AccessoryKeys(2)[1].frame == 24 &&
          f.app->AccessoryKeys(2)[1].parentModel == 1 && f.app->AccessoryKeys(2)[1].parentBone == 5 &&
          f.app->AccessoryKeys(2)[1].scale == 2.25f && f.app->AccessoryKeys(2)[1].opacity == 0.65f &&
          acc->position[0] == 1.5f && acc->rotation[2] == 0.3f &&
          acc->scale == 2.25f && acc->opacity == 0.65f &&
          acc->visible == 1 && acc->shadowEnabled == 0 &&
          acc->parentModel == 1 && acc->parentBone == 5,
          "AccessoryKeyFrameData insert & live accessory sync");
    Check(f.history.History(false) == MMS_OK && f.app->AccessoryKeys(2)[0].next == 0 &&
          f.app->AccessoryKeys(2)[1].frame == 0 && acc->scale == 1.0f && acc->opacity == 1.0f &&
          acc->parentModel == -1,
          "AccessoryKeyFrameData undo");
    Check(f.history.History(true) == MMS_OK && f.app->AccessoryKeys(2)[1].frame == 24 &&
          acc->scale == 2.25f && acc->opacity == 0.65f,
          "AccessoryKeyFrameData redo");

    // 2. Reject invalid opacity (>1), cyclic chain, and stale host mutation.
    f.Refresh();
    f.Root().accessory_keyframe_lists[2][1].transparency = 1.5f;
    Check(commitAcc("bad acc opacity") == MMS_E_ARGUMENT, "reject out-of-range AccessoryKey opacity");
    f.Refresh();
    f.Root().accessory_keyframe_lists[2][1].next_id = 1; // cycle
    Check(commitAcc("cyclic acc") == MMS_E_ARGUMENT, "reject cyclic AccessoryKey chain");
    f.Refresh();
    f.Root().accessory_keyframe_lists[2][1].scale = 3.0f;
    f.app->AccessoryKeys(2)[1].scale = 1.75f; // intervening host mutation
    Check(commitAcc("stale acc") == MMS_E_STALE, "reject stale AccessoryKey mutation");
    std::cout << "PASS Round 16D AccessoryKeyFrameData controlled write-back, live sync, undo/redo & rejection\n";
}

void AccessoryRecordHistory() {
    Scene f;
    auto acc = std::make_unique<mdl::AccessoryRecord>();
    acc->visible = 1; acc->shadowEnabled = 1; acc->additiveBlend = 0;
    acc->position[0] = 0.5f; acc->position[1] = 1.0f; acc->position[2] = -0.5f;
    acc->rotation[0] = 0.0f; acc->rotation[1] = 0.1f; acc->rotation[2] = 0.0f;
    acc->scale = 1.0f; acc->opacity = 1.0f;
    acc->parentModel = -1; acc->parentBone = 0;
    D3DMATERIAL9 accMaterials[4]{};
    acc->materials = accMaterials;
    acc->order = 2; acc->materialCount = 4; acc->currentMaterial = 1; acc->rowSelected = 0;
    std::strcpy(acc->name, "prop.x");
    f.app->state.objectSlots[3] = acc.get();
    struct Guard {
        MMDApp* app;
        SharedHistory* history;
        ~Guard() { history->Reset(); app->state.objectSlots[3] = nullptr; }
    } guard{f.app.get(), &f.history};

    auto commitRec = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "accessory record planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Edit all 13 live MMDAccessoryData scalar fields, verify publish, undo, redo.
    f.Refresh();
    auto* refA = static_cast<mmp::MMDAccessoryData*>(f.Root().object_list[3]);
    Check(refA != nullptr, "object_list[3] projected");
    refA->display = false;
    refA->pos_x = 3.25f; refA->pos_y = -1.5f; refA->pos_z = 4.0f;
    refA->rot_x = 0.2f; refA->rot_y = -0.3f; refA->rot_z = 0.4f;
    refA->scale = 2.5f;
    refA->follow_model = 1; refA->follow_bone = 8;
    refA->shadow = false; refA->additive = 1; refA->transparency = 0.45f;
    refA->draw_order = 5; refA->current_material = 3; refA->is_selected = 1;
    Check(commitRec("acc record edit") == MMS_OK &&
          acc->visible == 0 && acc->position[0] == 3.25f && acc->position[1] == -1.5f && acc->position[2] == 4.0f &&
          acc->rotation[0] == 0.2f && acc->rotation[1] == -0.3f && acc->rotation[2] == 0.4f &&
          acc->scale == 2.5f && acc->parentModel == 1 && acc->parentBone == 8 &&
          acc->shadowEnabled == 0 && acc->additiveBlend == 1 && acc->opacity == 0.45f &&
          acc->order == 5 && acc->currentMaterial == 3 && acc->rowSelected == 1,
          "MMDAccessoryData 16 scalar fields controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          acc->visible == 1 && acc->position[0] == 0.5f && acc->scale == 1.0f &&
          acc->parentModel == -1 && acc->additiveBlend == 0 && acc->opacity == 1.0f &&
          acc->order == 2 && acc->currentMaterial == 1 && acc->rowSelected == 0,
          "MMDAccessoryData undo");
    Check(f.history.History(true) == MMS_OK &&
          acc->visible == 0 && acc->scale == 2.5f && acc->opacity == 0.45f && acc->additiveBlend == 1 &&
          acc->order == 5 && acc->currentMaterial == 3 && acc->rowSelected == 1,
          "MMDAccessoryData redo");

    // 2. Reject immutable metadata mutation, out-of-range transparency, invalid current_material/is_selected, and stale host mutation.
    f.Refresh();
    static_cast<mmp::MMDAccessoryData*>(f.Root().object_list[3])->filename[0] = 'X';
    Check(commitRec("bad acc filename") == MMS_E_UNSUPPORTED, "reject immutable MMDAccessoryData filename edit");
    f.Refresh();
    static_cast<mmp::MMDAccessoryData*>(f.Root().object_list[3])->transparency = -0.1f;
    Check(commitRec("bad acc transparency") == MMS_E_ARGUMENT, "reject negative MMDAccessoryData transparency");
    f.Refresh();
    static_cast<mmp::MMDAccessoryData*>(f.Root().object_list[3])->current_material = 4;
    Check(commitRec("bad acc material") == MMS_E_ARGUMENT, "reject out-of-range MMDAccessoryData current_material");
    f.Refresh();
    static_cast<mmp::MMDAccessoryData*>(f.Root().object_list[3])->is_selected = 2;
    Check(commitRec("bad acc selected") == MMS_E_ARGUMENT, "reject invalid MMDAccessoryData is_selected");
    f.Refresh();
    static_cast<mmp::MMDAccessoryData*>(f.Root().object_list[3])->scale = 4.0f;
    acc->scale = 1.25f; // intervening host write
    Check(commitRec("stale acc record") == MMS_E_STALE, "reject stale MMDAccessoryData mutation");
    std::cout << "PASS Round 16E+16Q MMDAccessoryData 16 scalar fields controlled write-back, undo/redo & rejection\n";
}

void EnvScalarHistory() {
    Scene f;
    f.app->GravityDirection()[0] = 0.0f; f.app->GravityDirection()[1] = -1.0f; f.app->GravityDirection()[2] = 0.0f;
    f.app->GravityMagnitude() = 9.8f;
    f.app->GravityNoise() = 0;
    f.app->state.gravityNoiseEnabled = 0;
    f.app->ShadowDistance() = 0.01125f;
    f.app->ShadowMode() = 1;

    auto commitEnv = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "env scalar planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Edit all 8 gravity/shadow scalars, verify physics reset, undo, redo.
    f.Refresh();
    auto& r = f.Root();
    r.gravity_x = 0.2f; r.gravity_y = -0.8f; r.gravity_z = 0.4f;
    r.gravity_accel = 15.5f; r.gravity_noise = 9; r.gravity_keyframe_flag = true;
    r.self_shadow_param = 0.025f; r.self_shadow_mode = 2;
    Check(commitEnv("env scalars") == MMS_OK &&
          f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->GravityDirection()[0] == 0.2f && f.app->GravityDirection()[1] == -0.8f && f.app->GravityDirection()[2] == 0.4f &&
          f.app->GravityMagnitude() == 15.5f && f.app->GravityNoise() == 9 &&
          f.app->state.gravityNoiseEnabled == 1 &&
          f.app->ShadowDistance() == 0.025f && f.app->ShadowMode() == 2,
          "MMDMainData 8 gravity/shadow scalars controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.app->GravityDirection()[1] == -1.0f && f.app->GravityMagnitude() == 9.8f &&
          f.app->GravityNoise() == 0 && f.app->state.gravityNoiseEnabled == 0 &&
          f.app->ShadowDistance() == 0.01125f && f.app->ShadowMode() == 1,
          "MMDMainData gravity/shadow scalars undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->GravityMagnitude() == 15.5f && f.app->ShadowMode() == 2,
          "MMDMainData gravity/shadow scalars redo");

    // 2. Shadow-only edit must NOT require physics reset.
    f.Refresh();
    f.Root().self_shadow_mode = 0;
    Check(commitEnv("shadow only") == MMS_OK && !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->ShadowMode() == 0,
          "shadow-only edit does not trigger physics reset");

    // 3. Reject invalid shadow mode, NaN gravity, and stale host mutation.
    f.Refresh();
    f.Root().self_shadow_mode = 7;
    Check(commitEnv("bad shadow mode") == MMS_E_ARGUMENT, "reject invalid self_shadow_mode");
    f.Refresh();
    f.Root().gravity_accel = std::numeric_limits<float>::quiet_NaN();
    Check(commitEnv("nan gravity") == MMS_E_ARGUMENT, "reject NaN gravity_accel");
    f.Refresh();
    f.Root().gravity_noise = 12;
    f.app->GravityNoise() = 3; // intervening host write
    Check(commitEnv("stale gravity") == MMS_E_STALE, "reject stale gravity_noise mutation");
    std::cout << "PASS Round 16F MMDMainData 8 gravity/shadow scalars controlled write-back, undo/redo & rejection\n";
}

void ModelRecordHistory() {
    BoneScene f;
    mdl::MorphRecord morphs[2]{};
    auto* morphKeys = mdl::MorphKeyPoolCreate(4);
    f.first.record->morphs = morphs;
    f.first.record->morphCount = 2;
    f.first.record->morphKeys = morphKeys;
    f.first.record->displayState = 0;
    f.first.record->loadComplete = 1;
    f.first.record->selectedBone = 0;
    f.first.record->selectedMorphs[0] = -1;
    f.first.record->selectedMorphs[1] = -1;
    f.first.record->selectedMorphs[2] = -1;
    f.first.record->selectedMorphs[3] = -1;
    f.first.record->postLoadFlag2 = 0;
    f.first.record->edgeScale = 1.0f;
    f.first.record->toonFlag = 1;

    auto commitModel = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "model scalar planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Edit all 7 live editable MMDModelData scalar fields, verify write-back, undo, redo.
    f.Refresh();
    auto& m = f.ModelAt(1);
    m.character_transparency = 1;
    m.is_visible = 0;
    m.selected_bone = 1;
    m.morph_panel_index[0] = 0;
    m.morph_panel_index[1] = 1;
    m.morph_panel_index[2] = -1;
    m.morph_panel_index[3] = 0;
    m.additive_blend = 1;
    m.render_alpha = 0.5f;
    m.self_shadow_enabled = 0;
    Check(commitModel("model scalars") == MMS_OK &&
          f.first.record->displayState == 1 && f.first.record->loadComplete == 0 &&
          f.first.record->selectedBone == 1 &&
          f.first.record->selectedMorphs[0] == 0 && f.first.record->selectedMorphs[1] == 1 &&
          f.first.record->selectedMorphs[2] == -1 && f.first.record->selectedMorphs[3] == 0 &&
          f.first.record->postLoadFlag2 == 1 && f.first.record->edgeScale == 0.5f &&
          f.first.record->toonFlag == 0,
          "MMDModelData 7 live scalars controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.first.record->displayState == 0 && f.first.record->loadComplete == 1 &&
          f.first.record->selectedBone == 0 && f.first.record->selectedMorphs[1] == -1 &&
          f.first.record->postLoadFlag2 == 0 && f.first.record->edgeScale == 1.0f &&
          f.first.record->toonFlag == 1,
          "MMDModelData 7 live scalars undo");
    Check(f.history.History(true) == MMS_OK &&
          f.first.record->displayState == 1 && f.first.record->edgeScale == 0.5f &&
          f.first.record->toonFlag == 0,
          "MMDModelData 7 live scalars redo");

    // 2. Reject immutable metadata, out-of-range indices/alpha, and stale host mutation.
    f.Refresh();
    f.ModelAt(1).name_jp[0] = 'Z';
    Check(commitModel("bad model name") == MMS_E_UNSUPPORTED, "reject immutable MMDModelData name_jp edit");
    f.Refresh();
    f.ModelAt(1).selected_bone = 2;
    Check(commitModel("bad selected bone") == MMS_E_ARGUMENT, "reject out-of-range selected_bone");
    f.Refresh();
    f.ModelAt(1).morph_panel_index[2] = 2;
    Check(commitModel("bad morph panel index") == MMS_E_ARGUMENT, "reject out-of-range morph_panel_index");
    f.Refresh();
    f.ModelAt(1).render_alpha = -0.25f;
    Check(commitModel("bad render alpha") == MMS_E_ARGUMENT, "reject negative render_alpha");
    f.Refresh();
    f.ModelAt(1).render_alpha = 1.5f;
    f.first.record->edgeScale = 0.75f; // intervening host write
    Check(commitModel("stale model record") == MMS_E_STALE, "reject stale MMDModelData mutation");

    // 3. Round 16L: edit all 25 additional MMDModelData runtime scalars, verify write-back, undo, redo & rejection.
    f.first.record->edgeScale = 1.0f;
    f.Refresh();
    auto& m2 = f.ModelAt(1);
    m2.display_keyframe_cursor = 7;
    m2.config_kf_scan_pending = 1;
    m2.keyframe_slot_cursor = 42;
    m2.render_order = 2;
    m2.update_order = 3;
    m2.config_track_row = 5;
    m2.list_row_count = 120;
    m2.list_scroll = 14;
    m2.max_keyframe_frame = 3600;
    m2.bank_index = 4;
    m2.snapshot_head_index = 6;
    m2.undo_enabled = 1;
    m2.redo_enabled = 1;
    m2.english_mode_cached = true;
    m2.current_material = 9;
    m2.foot_ik_leg_length = 8.5f;
    m2.foot_ik_scale = 1.25f;
    m2.foot_ik_offset_y = 9.5f;
    m2.foot_ik_offset_x = 1.5f;
    m2.initial_pose_count = 64;
    m2.openni_version_code = 15;
    m2.list_selected_bone = 1;
    m2.center_bone_index = 0;
    m2.display_frame_combo_index = 3;
    Check(commitModel("model 24 extended scalars") == MMS_OK &&
          f.first.record->displayKeyCursor == 7 && f.first.record->displayTrackActive == 1 &&
          f.first.record->searchCursor == 42 && f.first.record->comboSelIndex == 2 &&
          f.first.record->comboSelIndex2 == 3 && f.first.record->boneListSelLine == 5 &&
          f.first.record->boneListRows == 120 && f.first.record->boneListPos == 14 &&
          f.first.record->maxFrame == 3600 && f.first.record->undoState[0] == 4 &&
          f.first.record->undoState[1] == 6 && f.first.record->undoDirty == 1 &&
          f.first.record->redoDirty == 1 && f.first.record->physicsFlags == 1 &&
          f.first.record->toonShared == 9 && f.first.record->lightDir[0] == 8.5f &&
          f.first.record->lightDir[1] == 1.25f && f.first.record->lightDir[2] == 9.5f &&
          f.first.record->legIkXOffset == 1.5f && f.first.record->matMisc == 64 &&
          f.first.record->openniVersion == 15 &&
          f.first.record->displayRootBone == 1 && f.first.record->centerBone == 0 &&
          f.first.record->frameRegistrationSelection == 3,
          "Round 16L MMDModelData 24 extended scalars controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.first.record->displayKeyCursor == 0 && f.first.record->searchCursor == 0 &&
          f.first.record->maxFrame == 0 && f.first.record->undoState[0] == 0 &&
          f.first.record->lightDir[0] == 0.0f && f.first.record->matMisc == 0 &&
          f.first.record->frameRegistrationSelection == 0,
          "Round 16L MMDModelData 24 extended scalars undo");
    Check(f.history.History(true) == MMS_OK &&
          f.first.record->displayKeyCursor == 7 && f.first.record->maxFrame == 3600 &&
          f.first.record->lightDir[0] == 8.5f && f.first.record->frameRegistrationSelection == 3,
          "Round 16L MMDModelData 24 extended scalars redo");
    f.Refresh();
    f.ModelAt(1).bank_index = 30;
    Check(commitModel("bad bank_index") == MMS_E_ARGUMENT, "reject out-of-range bank_index");
    f.Refresh();
    f.ModelAt(1).foot_ik_scale = std::numeric_limits<float>::quiet_NaN();
    Check(commitModel("nan foot_ik_scale") == MMS_E_ARGUMENT, "reject NaN foot_ik_scale");
    f.Refresh();
    f.ModelAt(1).initial_pose_count = 20000;
    Check(commitModel("bad initial_pose_count") == MMS_E_ARGUMENT, "reject out-of-range initial_pose_count");
    std::cout << "PASS Round 16L MMDModelData 24 extended runtime scalars controlled write-back, undo/redo & rejection\n";
    f.first.record->morphs = nullptr;
    f.first.record->morphCount = 0;
    f.first.record->morphKeys = nullptr;
    mdl::MorphKeyPoolDestroy(morphKeys);
    std::cout << "PASS Round 16G MMDModelData 7 live scalars controlled write-back, undo/redo & rejection\n";
}

void ViewToggleHistory() {
    Scene f;
    f.app->state.groundGridEnabled = 0;
    f.app->state.fpsOverlayEnabled = 0;
    f.app->state.playbackLoopEnabled = 0;
    f.app->state.playbackReturnsToStartFrame = 0;
    f.app->state.groundShadowEnabled = 0;
    f.app->state.characterTransparentMode = 0;
    f.app->state.followCameraEnabled = 0;
    f.app->state.playbackStartsAtCurrentFrame = 0;
    f.app->state.projectedShadowBlendEnabled = 0;
    f.app->state.selfShadowEnabled = 0;
    f.app->state.blackBackgroundEnabled = 0;
    f.app->state.modelNonDisplayMode = 0;
    f.app->state.wavPlaysOnFrameMove = 0;
    f.app->state.floorVisible = 0;
    f.app->state.wireframeRenderingEnabled = 0;
    f.app->state.rigidBodyDisplayEnabled = 0;
    f.app->state.selfShadowCompositionEnabled = 0;
    f.app->state.fpsLimit = 30.0f;
    f.app->state.modelOutlineColorRed = 0;
    f.app->state.modelOutlineColorGreen = 0;
    f.app->state.modelOutlineColorBlue = 0;

    auto commitView = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "view toggle planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Edit all 21 viewport/display/playback toggles & scalars, verify write-back, undo, redo.
    f.Refresh();
    auto& r = f.Root();
    r.show_axis = true;
    r.show_info = true;
    r.repeat_playback = 1;
    r.stop_at_stop_frame = 1;
    r.ground_shadow_enabled = true;
    r.character_transparency = true;
    r.camera_light_tracking = true;
    r.play_from_current_frame = true;
    r.ground_shadow_transparency = true;
    r.self_shadow_enabled = true;
    r.black_background = true;
    r.character_hidden = true;
    r.menu_11c_flag = true;
    r.menu_11d_flag = true;
    r.show_wireframe = true;
    r.display_bodies = true;
    r.shadow_map_preview = true;
    r.fps = 60.0f;
    r.color_dialog_r = 12;
    r.color_dialog_g = 34;
    r.color_dialog_b = 56;
    const auto r1 = commitView("view toggles");
    if (r1 != MMS_OK) std::cerr << "view toggles commit result=" << r1 << "\n";
    Check(r1 == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->state.groundGridEnabled == 1 && f.app->state.fpsOverlayEnabled == 1 &&
          f.app->state.playbackLoopEnabled == 1 && f.app->state.playbackReturnsToStartFrame == 1 &&
          f.app->state.groundShadowEnabled == 1 && f.app->state.characterTransparentMode == 1 &&
          f.app->state.followCameraEnabled == 1 && f.app->state.playbackStartsAtCurrentFrame == 1 &&
          f.app->state.projectedShadowBlendEnabled == 1 && f.app->state.selfShadowEnabled == 1 &&
          f.app->state.blackBackgroundEnabled == 1 && f.app->state.modelNonDisplayMode == 1 &&
          f.app->state.wavPlaysOnFrameMove == 1 && f.app->state.floorVisible == 1 &&
          f.app->state.wireframeRenderingEnabled == 1 && f.app->state.rigidBodyDisplayEnabled == 1 &&
          f.app->state.selfShadowCompositionEnabled == 1 && f.app->state.fpsLimit == 60.0f &&
          f.app->state.modelOutlineColorRed == 12 && f.app->state.modelOutlineColorGreen == 34 &&
          f.app->state.modelOutlineColorBlue == 56,
          "MMDMainData 21 view/playback toggles controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.app->state.groundGridEnabled == 0 && f.app->state.groundShadowEnabled == 0 &&
          f.app->state.selfShadowEnabled == 0 && f.app->state.floorVisible == 0 &&
          f.app->state.wireframeRenderingEnabled == 0 && f.app->state.fpsLimit == 30.0f &&
          f.app->state.modelOutlineColorRed == 0 && f.app->state.modelOutlineColorBlue == 0,
          "MMDMainData 21 view/playback toggles undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->state.wireframeRenderingEnabled == 1 && f.app->state.fpsLimit == 60.0f &&
          f.app->state.modelOutlineColorGreen == 34,
          "MMDMainData 21 view/playback toggles redo");

    // 2. Reject invalid fps, out-of-range outline color, non-boolean flag, and stale host mutation.
    f.Refresh();
    f.Root().fps = 0.0f;
    Check(commitView("zero fps") == MMS_E_ARGUMENT, "reject non-positive fps");
    f.Refresh();
    f.Root().color_dialog_r = 256;
    Check(commitView("bad outline r") == MMS_E_ARGUMENT, "reject out-of-range color_dialog_r");
    f.Refresh();
    f.Root().repeat_playback = 2;
    Check(commitView("bad repeat flag") == MMS_E_ARGUMENT, "reject non-boolean repeat_playback");
    f.Refresh();
    f.Root().show_wireframe = false;
    f.app->state.wireframeRenderingEnabled = 0; // intervening host write
    Check(commitView("stale wireframe") == MMS_E_STALE, "reject stale show_wireframe mutation");
    std::cout << "PASS Round 16H MMDMainData 21 view/playback toggles controlled write-back, undo/redo & rejection\n";
}

void SessionParamHistory() {
    Scene f;
    f.app->state.aviRecordFps = 30.0f;
    f.app->state.sidebarRatio = 0.25f;
    f.app->state.aviScale = 1.0f;
    f.app->state.pictureScale = 1.0f;
    f.app->state.frameNormalization = 50;

    auto commitParam = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "session param planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Edit all 27 playback/record/panel/media parameters, verify write-back, undo, redo.
    f.Refresh();
    auto& r = f.Root();
    r.camera_panel_open = true; r.light_panel_open = true; r.accessory_panel_open = true;
    r.bone_panel_open = true; r.facial_panel_open = true; r.self_shadow_panel_open = true;
    r.play_start_time = 2.5f; r.play_stop_time = 120.0f;
    r.bone_offset_x = 1.25f; r.bone_offset_y = -2.5f; r.bone_offset_z = 3.75f;
    r.record_start_frame = 10; r.record_end_frame = 300; r.record_fps = 60.0f;
    r.record_audio = true; r.record_fullscreen = 1; r.record_output_mode = 2;
    r.save_cpu_power = true; r.master_volume = 80; r.view_width_ratio = 0.35f;
    r.avi_offset_x = 15; r.avi_offset_y = -10; r.avi_scale = 1.5f;
    r.bmp_enabled = true; r.bmp_offset_x = 8; r.bmp_offset_y = 12; r.bmp_scale = 2.0f;
    Check(commitParam("session params") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->state.optflag[1] == 1 && f.app->state.optflag[6] == 1 &&
          f.app->state.playbackStartSeconds == 2.5f && f.app->state.playbackEndSeconds == 120.0f &&
          f.app->state.modelOffsetX == 1.25f && f.app->state.modelOffsetY == -2.5f && f.app->state.modelOffsetZ == 3.75f &&
          f.app->state.aviRecordStartFrame == 10 && f.app->state.aviRecordEndFrame == 300 &&
          f.app->state.aviRecordFps == 60.0f && f.app->state.aviIncludeWave == 1 &&
          f.app->state.aviStereoOutput == 1 && f.app->state.aviStereoWidthMultiplier == 2 &&
          f.app->state.frameVolumeControlEnabled == 1 && f.app->state.frameNormalization == 80 &&
          f.app->state.sidebarRatio == 0.35f &&
          f.app->state.aviOffsetX == 15 && f.app->state.aviOffsetY == -10 && f.app->state.aviScale == 1.5f &&
          f.app->state.pictureBackgroundEnabled == 1 && f.app->state.pictureOffsetX == 8 &&
          f.app->state.pictureOffsetY == 12 && f.app->state.pictureScale == 2.0f,
          "MMDMainData 27 session/record/panel/media params controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.app->state.optflag[1] == 0 && f.app->state.playbackStartSeconds == 0.0f &&
          f.app->state.aviRecordFps == 30.0f && f.app->state.frameNormalization == 50 &&
          f.app->state.sidebarRatio == 0.25f && f.app->state.pictureBackgroundEnabled == 0 &&
          f.app->state.pictureScale == 1.0f,
          "MMDMainData 27 session/record/panel/media params undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->state.optflag[1] == 1 && f.app->state.aviRecordFps == 60.0f &&
          f.app->state.frameNormalization == 80 && f.app->state.pictureScale == 2.0f,
          "MMDMainData 27 session/record/panel/media params redo");

    // 2. Reject invalid ranges and stale host mutation.
    f.Refresh();
    f.Root().record_fps = 0.0f;
    Check(commitParam("zero record fps") == MMS_E_ARGUMENT, "reject non-positive record_fps");
    f.Refresh();
    f.Root().master_volume = 101;
    Check(commitParam("bad volume") == MMS_E_ARGUMENT, "reject out-of-range master_volume");
    f.Refresh();
    f.Root().view_width_ratio = 1.5f;
    Check(commitParam("bad ratio") == MMS_E_ARGUMENT, "reject out-of-range view_width_ratio");
    f.Refresh();
    f.Root().record_start_frame = -1;
    Check(commitParam("neg record frame") == MMS_E_ARGUMENT, "reject negative record_start_frame");
    f.Refresh();
    f.Root().master_volume = 40;
    f.app->state.frameNormalization = 65; // intervening host write
    Check(commitParam("stale volume") == MMS_E_STALE, "reject stale master_volume mutation");
    std::cout << "PASS Round 16I MMDMainData 27 session/record/panel/media params controlled write-back, undo/redo & rejection\n";
}

void WorkspaceParamHistory() {
    Scene f;
    f.app->state.renderW = 1280;
    f.app->state.renderH = 720;
    f.app->state.sidebarWidth = 280;
    f.app->state.separateWindowSidebarWidth = 240;
    f.app->state.selectedRigidIndex = -1;
    f.app->state.selectedJointIndex = -1;
    f.app->state.savedPlaybackPhysicsMode = 2;

    auto commitWs = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "workspace param planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. Edit all 21 workspace/output/selection/euler/avi scalars, verify write-back, undo, redo.
    f.Refresh();
    auto& r = f.Root();
    r.camera_watch_mode = 1;
    r.english_mode = true;
    r.avi_is_30fps = true;
    r.menu_10f_flag = true;
    r.camera_bone_trace_mode = true;
    r.camera_eye_x = 1.5f; r.camera_eye_y = -2.5f;
    r.euler_x = 15.0f; r.euler_y = -30.0f; r.euler_z = 45.0f;
    r.output_width = 1920; r.output_height = 1080;
    r.view_width = 320; r.view_width_backup = 300;
    r.selected_rigid_body = 5; r.selected_joint = 8;
    r.avi_playing = 1; r.avi_sample_first = 10; r.avi_sample_last = 500; r.avi_out_frame = 42;
    r.physics_mode_backup = 3;
    Check(commitWs("workspace params") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->state.cameraReferenceMode == 1 && f.app->state.englishUI == 1 &&
          f.app->state.aviUsesThirtyFpsTiming == 1 && f.app->state.playbackAlwaysOnOffMode == 1 &&
          f.app->state.viewDirty == 1 &&
          f.app->state.viewOffsetX == 1.5f && f.app->state.viewOffsetY == -2.5f &&
          f.app->state.eulerX == 15.0f && f.app->state.eulerY == -30.0f && f.app->state.eulerZ == 45.0f &&
          f.app->state.renderW == 1920 && f.app->state.renderH == 1080 &&
          f.app->state.sidebarWidth == 320 && f.app->state.separateWindowSidebarWidth == 300 &&
          f.app->state.selectedRigidIndex == 5 && f.app->state.selectedJointIndex == 8 &&
          f.app->state.aviBackgroundEnabled == 1 && f.app->state.aviStreamStart == 10 &&
          f.app->state.aviStreamEnd == 500 && f.app->state.aviBackgroundSample == 42 &&
          f.app->state.savedPlaybackPhysicsMode == 3,
          "MMDMainData 21 workspace/output/selection params controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.app->state.renderW == 1280 && f.app->state.renderH == 720 &&
          f.app->state.sidebarWidth == 280 && f.app->state.selectedRigidIndex == -1 &&
          f.app->state.englishUI == 0 && f.app->state.eulerX == 0.0f &&
          f.app->state.savedPlaybackPhysicsMode == 2,
          "MMDMainData 21 workspace/output/selection params undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->state.renderW == 1920 && f.app->state.selectedJointIndex == 8 &&
          f.app->state.englishUI == 1 && f.app->state.eulerZ == 45.0f,
          "MMDMainData 21 workspace/output/selection params redo");

    // 2. Reject invalid ranges and stale host mutation.
    f.Refresh();
    f.Root().output_width = 0;
    Check(commitWs("zero output width") == MMS_E_ARGUMENT, "reject non-positive output_width");
    f.Refresh();
    f.Root().selected_rigid_body = -2;
    Check(commitWs("bad rigid index") == MMS_E_ARGUMENT, "reject selected_rigid_body < -1");
    f.Refresh();
    f.Root().physics_mode_backup = 9;
    Check(commitWs("bad physics backup") == MMS_E_ARGUMENT, "reject out-of-range physics_mode_backup");
    f.Refresh();
    f.Root().euler_x = std::numeric_limits<float>::quiet_NaN();
    Check(commitWs("nan euler") == MMS_E_ARGUMENT, "reject NaN euler_x");
    f.Refresh();
    f.Root().view_width = 360;
    f.app->state.sidebarWidth = 290; // intervening host write
    Check(commitWs("stale view width") == MMS_E_STALE, "reject stale view_width mutation");
    std::cout << "PASS Round 16J MMDMainData 21 workspace/output/selection params controlled write-back, undo/redo & rejection\n";
}
void EditorStateHistory() {
    Scene f;
    f.app->state.accessoryRenderSplitOrder = 1;
    f.app->state.messageSeen = 1;
    f.app->state.windowLayoutReady = 1;
    f.app->state.fpsLimitSaved = 30.0f;

    auto commitEd = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "editor state planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    auto& r = f.Root();
    r.rebuild_request = true;
    r.play_request = true;
    r.screenshot_request = true;
    r.menu_125_flag = true;
    r.menu_126_flag = true;
    r.menu_127_flag = true;
    r.kinect_driving = true;
    r.audio_resync_done = true;
    r.camera_rebuild_request = true;
    r.suppress_cell_select = true;
    r.wav_loaded = true;
    r.project_dirty = true;
    r.model_ext_dirty = true;
    r.menu124_timer_flag = 5;
    r.allow_paint_update = false;
    r.kinect_saved_value = 60.0f;
    r.screenshot_mode = 2;
    r.draw_mode = 1;
    r.render_repeat_count = 3;
    r.avi_sample_offset = 12;
    r.pre_acs_num = 4;
    r.ui_update_age = 9;
    Check(commitEd("editor state 22") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->state.physicsResetPending == 1 &&
          f.app->state.playbackFrameChanged == 1 && f.app->state.timelineAdvanceDue == 1 &&
          f.app->state.kinectMirrorEnabled == 1 && f.app->state.kinectInitLostBone == 1 &&
          f.app->state.depthTextureCompositionEnabled == 1 && f.app->state.kinectCaptureActive == 1 &&
          f.app->state.automaticFrameAdvanceEnabled == 1 && f.app->state.modelReloadPending == 1 &&
          f.app->state.timelineRangeApplyEnabled == 1 &&
          f.app->state.waveEnabled == 1 && f.app->state.sceneModified == 1 &&
          f.app->state.enhancedModelDirty == 1 && f.app->state.autoRepeat == 5 &&
          f.app->state.windowLayoutReady == 0 && f.app->state.fpsLimitSaved == 60.0f &&
          f.app->state.captureMode == 2 && f.app->state.coordinateSystem == 1 &&
          f.app->state.activeRenderPass == 3 && f.app->state.a0B10 == 12 &&
          f.app->state.accessoryRenderSplitOrder == 4 && f.app->state.messageSeen == 9,
          "Round 16K 22 editor state scalars controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.app->state.physicsResetPending == 0 && f.app->state.autoRepeat == 0 &&
          f.app->state.windowLayoutReady == 1 && f.app->state.fpsLimitSaved == 30.0f &&
          f.app->state.captureMode == 0 && f.app->state.accessoryRenderSplitOrder == 1 &&
          f.app->state.messageSeen == 1,
          "Round 16K 22 editor state scalars undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->state.physicsResetPending == 1 && f.app->state.autoRepeat == 5 &&
          f.app->state.windowLayoutReady == 0 && f.app->state.accessoryRenderSplitOrder == 4,
          "Round 16K 22 editor state scalars redo");

    f.Refresh();
    f.Root().draw_mode = 9;
    Check(commitEd("bad draw_mode") == MMS_E_ARGUMENT, "reject out-of-range draw_mode");
    f.Refresh();
    f.Root().pre_acs_num = -1;
    Check(commitEd("bad pre_acs_num") == MMS_E_ARGUMENT, "reject negative pre_acs_num");
    f.Refresh();
    f.Root().kinect_saved_value = std::numeric_limits<float>::infinity();
    Check(commitEd("inf kinect_saved_value") == MMS_E_ARGUMENT, "reject non-finite kinect_saved_value");
    f.Refresh();
    f.Root().screenshot_mode = 1;
    f.app->state.captureMode = 3; // intervening host write
    Check(commitEd("stale screenshot_mode") == MMS_E_STALE, "reject stale screenshot_mode");
    std::cout << "PASS Round 16K MMDMainData 22 editor state scalars controlled write-back, undo/redo & rejection\n";
}
void PathBlockHistory() {
    Scene f;
    std::wcscpy(f.app->state.wavPath, L"C:\\old\\audio.wav");
    std::wcscpy(f.app->state.dirModel, L"C:\\old\\models");

    auto commitPaths = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "path block planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    auto& r = f.Root();
    std::wcscpy(r.wav_file_path, L"D:\\proj\\bgm.wav");
    std::wcscpy(r.avi_path, L"D:\\proj\\bg.avi");
    std::wcscpy(r.bmp_path, L"D:\\proj\\bg.bmp");
    std::wcscpy(r.work_dir_path, L"D:\\proj\\work");
    std::wcscpy(r.pmm_path, L"D:\\proj\\scene.pmm");
    std::wcscpy(r.dir_model, L"D:\\proj\\model");
    std::wcscpy(r.dir_userfile, L"D:\\proj\\user");
    std::wcscpy(r.dir_accessory, L"D:\\proj\\acc");
    std::wcscpy(r.dir_motion, L"D:\\proj\\motion");
    std::wcscpy(r.dir_pose, L"D:\\proj\\pose");
    std::wcscpy(r.dir_wave, L"D:\\proj\\wave");
    std::wcscpy(r.dir_background, L"D:\\proj\\bg");
    Check(commitPaths("paths 12") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          std::wcscmp(f.app->state.wavPath, L"D:\\proj\\bgm.wav") == 0 &&
          std::wcscmp(f.app->state.aviBackgroundPath, L"D:\\proj\\bg.avi") == 0 &&
          std::wcscmp(f.app->state.pictureBackgroundPath, L"D:\\proj\\bg.bmp") == 0 &&
          std::wcscmp(f.app->state.exeDir, L"D:\\proj\\work") == 0 &&
          std::wcscmp(f.app->state.envFileName, L"D:\\proj\\scene.pmm") == 0 &&
          std::wcscmp(f.app->state.dirModel, L"D:\\proj\\model") == 0 &&
          std::wcscmp(f.app->state.dirUser, L"D:\\proj\\user") == 0 &&
          std::wcscmp(f.app->state.dirAccs, L"D:\\proj\\acc") == 0 &&
          std::wcscmp(f.app->state.dirMotion, L"D:\\proj\\motion") == 0 &&
          std::wcscmp(f.app->state.dirPose, L"D:\\proj\\pose") == 0 &&
          std::wcscmp(f.app->state.dirWave, L"D:\\proj\\wave") == 0 &&
          std::wcscmp(f.app->state.dirBg, L"D:\\proj\\bg") == 0,
          "Round 16K 12 wide-char paths controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          std::wcscmp(f.app->state.wavPath, L"C:\\old\\audio.wav") == 0 &&
          std::wcscmp(f.app->state.dirModel, L"C:\\old\\models") == 0 &&
          f.app->state.envFileName[0] == L'\0',
          "Round 16K 12 wide-char paths undo");
    Check(f.history.History(true) == MMS_OK &&
          std::wcscmp(f.app->state.wavPath, L"D:\\proj\\bgm.wav") == 0 &&
          std::wcscmp(f.app->state.dirBg, L"D:\\proj\\bg") == 0,
          "Round 16K 12 wide-char paths redo");

    // Reject unterminated wide-char path buffer.
    f.Refresh();
    std::wmemset(f.Root().wav_file_path, L'A', 256);
    Check(commitPaths("unterminated wav") == MMS_E_ARGUMENT, "reject unterminated wide-char path");
    // Reject stale host mutation.
    f.Refresh();
    std::wcscpy(f.Root().dir_pose, L"D:\\proj\\pose2");
    std::wcscpy(f.app->state.dirPose, L"D:\\proj\\other");
    Check(commitPaths("stale dir_pose") == MMS_E_STALE, "reject stale dir_pose mutation");
    std::cout << "PASS Round 16K MMDMainData 12 wide-char paths controlled write-back, undo/redo & rejection\n";
}
void WindowUiStateHistory() {
    Scene f;
    f.app->state.milliToSec = 0.001f;
    f.app->state.recRTW = 1280;
    f.app->state.recRTH = 720;

    auto commitWui = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "window ui state planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    auto& r = f.Root();
    r.joint_edit_mode = true;
    r.placement_saved = true;
    r.fs_transition = true;
    r.nvapi_stereo_active = true;
    r.audio_reinit_pending = true;
    r.rec_window_open = true;
    r.openni_ready = true;
    r.openni_version_code = 15;
    r.camera_matrix_dirty = true;
    r.physics_mode3_redraw_pending = true;
    r.window_maximized = 1;
    r.blink_interval_guard = 3;
    r.frame_time_sec = 4.5f;
    r.ui_refresh_timer = 0.25f;
    r.gravity_jitter_timer = 1.75f;
    r.frame_delta = 0.033f;
    r.ms_to_sec = 0.002f;
    r.recorded_frame_count = 150;
    r.avi_record_start_frame = 30;
    r.saved_backbuffer_width = 1920;
    r.saved_backbuffer_height = 1080;
    r.avi_width = 640;
    r.avi_height = 480;
    r.bmp_width = 800;
    r.bmp_height = 600;
    r.client_rect = {10, 20, 1290, 740};
    r.window_rect_normal = {50, 60, 1024, 768};
    Check(commitWui("window ui state 27") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->state.physicsEditorJointPage == 1 && f.app->state.fullscreenFlagsSaved == 1 &&
          f.app->state.recordFullscreenActive == 1 && f.app->state.stereoActivated == 1 &&
          f.app->state.a02B6 == 1 && f.app->state.timelineAdvanceRequested == 1 &&
          f.app->state.depthDeviceEnabled == 1 && f.app->state.openniVersion == 15 &&
          f.app->state.cameraAttachmentTransformSuppressed == 1 && f.app->state.physicsBodiesMoved == 1 &&
          f.app->state.separateWindowMaximized == 1 && f.app->state.blinkPhase == 3 &&
          f.app->state.playbackCursorSeconds == 4.5f && f.app->state.keyRepeatTimer == 0.25f &&
          f.app->state.gravityNoiseTimer == 1.75f && f.app->state.deltaTime == 0.033f &&
          f.app->state.milliToSec == 0.002f && f.app->state.recordedFrameCount == 150 &&
          f.app->state.recordSavedFrame == 30 && f.app->state.recRTW == 1920 &&
          f.app->state.recRTH == 1080 && f.app->state.aviFrameWidth == 640 &&
          f.app->state.aviFrameHeight == 480 && f.app->state.pictureWidth == 800 &&
          f.app->state.pictureHeight == 600 &&
          f.app->state.hideRight == 10 && f.app->state.hideBottom == 740 &&
          f.app->state.separateWindowX == 50 && f.app->state.separateWindowHeight == 768,
          "Round 16M 27 window/display/timing fields controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          f.app->state.physicsEditorJointPage == 0 && f.app->state.openniVersion == 0 &&
          f.app->state.milliToSec == 0.001f && f.app->state.recRTW == 1280 &&
          f.app->state.hideRight == 0 && f.app->state.separateWindowX == 0,
          "Round 16M 27 window/display/timing fields undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->state.physicsEditorJointPage == 1 && f.app->state.recRTW == 1920 &&
          f.app->state.separateWindowWidth == 1024,
          "Round 16M 27 window/display/timing fields redo");

    f.Refresh();
    f.Root().ms_to_sec = 0.0f;
    Check(commitWui("zero ms_to_sec") == MMS_E_ARGUMENT, "reject non-positive ms_to_sec");
    f.Refresh();
    f.Root().avi_width = -1;
    Check(commitWui("neg avi_width") == MMS_E_ARGUMENT, "reject negative avi_width");
    f.Refresh();
    f.Root().recorded_frame_count = 200;
    f.app->state.recordedFrameCount = 151; // intervening host write
    Check(commitWui("stale recorded_frame_count") == MMS_E_STALE, "reject stale recorded_frame_count");
    std::cout << "PASS Round 16M MMDMainData 27 window/display/timing fields controlled write-back, undo/redo & rejection\n";
}
void MaterialRecordHistory() {
    BoneScene f;
    mdl::ModelMaterialRecord mats[2]{};
    mats[0].diffuse[0] = 0.8f; mats[0].diffuse[1] = 0.7f; mats[0].diffuse[2] = 0.6f; mats[0].diffuse[3] = 1.0f;
    mats[0].specularPower = 5.0f;
    mats[0].faceVertexCount = 36;
    mats[0].toonReference = 2;
    mats[0].doubleSided = 1;
    mats[0].edgeSize = 1.0f;
    mats[0].flags = mmp::MMDMaterialData::kFlagDoubleSided | mmp::MMDMaterialData::kFlagEdge;
    mats[0].sphereMode = 1;
    std::wcscpy(mats[0].texturePath, L"tex\\skin.png");
    std::wcscpy(mats[0].spherePath, L"spa\\base.sph");
    std::wcscpy(mats[0].toonPath, L"toon\\t01.bmp");
    f.first.record->materials = mats;
    f.first.record->materialCount = 2;

    auto commitMat = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "material planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.view = std::make_shared<LegacySceneMemoryView>();
    f.Refresh(true);
    auto& mat = f.ModelAt(1).materials[0];
    mat.material.Diffuse = {0.2f, 0.3f, 0.4f, 0.9f};
    mat.material.Ambient = {0.2f, 0.3f, 0.4f, 0.9f};
    mat.material.Specular = {0.5f, 0.6f, 0.7f, 1.0f};
    mat.material.Emissive = {0.1f, 0.15f, 0.2f, 1.0f};
    mat.material.Power = 12.5f;
    std::wcscpy(mat.texture_path, L"tex\\new_skin.png");
    std::wcscpy(mat.sphere_path, L"spa\\shine.spa");
    mat.toon_index = 5;
    mat.edge_enabled = 0;
    mat.edge_color[0] = 0.1f; mat.edge_color[1] = 0.2f; mat.edge_color[2] = 0.3f; mat.edge_color[3] = 0.8f;
    mat.edge_size = 2.25f;
    std::wcscpy(mat.toon_path, L"toon\\custom.bmp");
    mat.material_flag = mmp::MMDMaterialData::kFlagGroundShadow | mmp::MMDMaterialData::kFlagSelfShadowMap;
    mat.sphere_mode = 2;
    Check(commitMat("material 10 fields") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          mats[0].diffuse[0] == 0.2f && mats[0].diffuse[3] == 0.9f &&
          mats[0].specular[0] == 0.5f && mats[0].ambient[0] == 0.1f &&
          mats[0].specularPower == 12.5f &&
          std::wcscmp(mats[0].texturePath, L"tex\\new_skin.png") == 0 &&
          std::wcscmp(mats[0].spherePath, L"spa\\shine.spa") == 0 &&
          mats[0].toonReference == 5 && mats[0].doubleSided == 0 &&
          mats[0].edgeColor[0] == 0.1f && mats[0].edgeColor[3] == 0.8f &&
          mats[0].edgeSize == 2.25f &&
          std::wcscmp(mats[0].toonPath, L"toon\\custom.bmp") == 0 &&
          mats[0].flags == (mmp::MMDMaterialData::kFlagGroundShadow | mmp::MMDMaterialData::kFlagSelfShadowMap) &&
          mats[0].sphereMode == 2,
          "Round 16N MMDMaterialData 10 fields controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          mats[0].diffuse[0] == 0.8f && mats[0].specularPower == 5.0f &&
          std::wcscmp(mats[0].texturePath, L"tex\\skin.png") == 0 &&
          mats[0].toonReference == 2 && mats[0].edgeSize == 1.0f && mats[0].sphereMode == 1,
          "Round 16N MMDMaterialData 10 fields undo");
    Check(f.history.History(true) == MMS_OK &&
          mats[0].diffuse[0] == 0.2f && mats[0].specularPower == 12.5f &&
          std::wcscmp(mats[0].toonPath, L"toon\\custom.bmp") == 0 && mats[0].sphereMode == 2,
          "Round 16N MMDMaterialData 10 fields redo");

    // Reject immutable face_index_count, out-of-range sphere_mode/edge_size, and stale mutation.
    f.Refresh(true);
    f.ModelAt(1).materials[0].face_index_count = 72;
    Check(commitMat("bad face_index_count") == MMS_E_UNSUPPORTED, "reject immutable face_index_count");
    f.Refresh(true);
    f.ModelAt(1).materials[0].sphere_mode = 9;
    Check(commitMat("bad sphere_mode") == MMS_E_ARGUMENT, "reject out-of-range sphere_mode");
    f.Refresh(true);
    f.ModelAt(1).materials[0].edge_size = -1.0f;
    Check(commitMat("neg edge_size") == MMS_E_ARGUMENT, "reject negative edge_size");
    f.Refresh(true);
    f.ModelAt(1).materials[0].edge_size = 3.0f;
    mats[0].edgeSize = 1.5f; // intervening host write
    Check(commitMat("stale material") == MMS_E_STALE, "reject stale material mutation");

    f.first.record->materials = nullptr;
    f.first.record->materialCount = 0;
    std::cout << "PASS Round 16N MMDMaterialData 10 fields controlled write-back, undo/redo & rejection\n";
}
void PhysicsRecordHistory() {
    BoneScene f;
    mdl::RigidRecord rigids[2]{};
    std::strcpy(rigids[0].name, "rigid0");
    rigids[0].boneIndex = 0;
    rigids[0].group = 1;
    rigids[0].noCollapse = 0xFFFF;
    rigids[0].shape = 1;
    rigids[0].size[0] = 1.0f; rigids[0].size[1] = 2.0f; rigids[0].size[2] = 3.0f;
    rigids[0].mass = 2.5f;
    rigids[0].mode = 1;
    rigids[0].linearDamping = 0.2f;
    rigids[0].angularDamping = 0.3f;
    rigids[0].restitution = 0.1f;
    rigids[0].friction = 0.5f;
    rigids[0].keyData = reinterpret_cast<void*>(static_cast<intptr_t>(77));

    mdl::JointRecord joints[1]{};
    std::strcpy(joints[0].name, "joint0");
    joints[0].rigidA = 0;
    joints[0].rigidB = 1;
    joints[0].constraint = 9;
    joints[0].radiusBound = 4.0f;

    f.first.record->rigidTable = rigids;
    f.first.record->rigidCount = 2;
    f.first.record->jointTable = joints;
    f.first.record->jointCount = 1;

    auto commitPhys = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        Check(change != nullptr, "physics planner returned change");
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.view = std::make_shared<LegacySceneMemoryView>();
    f.Refresh(true);
    auto& rb = f.ModelAt(1).rigid_bodies[0];
    std::strcpy(rb.name, "rigid_edit");
    rb.bone_index = 1;
    rb.group = 4;
    rb.collision_mask = 0x0F0F;
    rb.shape = 2;
    rb.size[0] = 0.5f; rb.size[1] = 1.5f; rb.size[2] = 2.5f;
    rb.position[0] = 1.0f; rb.position[1] = -2.0f; rb.position[2] = 3.0f;
    rb.rotation[0] = 0.1f; rb.rotation[1] = 0.2f; rb.rotation[2] = 0.3f;
    rb.mass = 5.0f;
    rb.mode = 2;
    rb.physics_with_bone = true;
    rb.no_physics = false;
    rb.linear_damping = 0.4f;
    rb.angular_damping = 0.6f;
    rb.restitution = 0.25f;
    rb.friction = 0.75f;
    rb.world_matrix_inv._11 = 2.0f;
    rb.world_matrix_inv._44 = 1.0f;

    auto& jt = f.ModelAt(1).joints[0];
    std::strcpy(jt.name, "joint_edit");
    jt.rigid_body_a_index = 1;
    jt.rigid_body_b_index = 0;
    jt.position[0] = 0.5f; jt.position[1] = 1.0f; jt.position[2] = -0.5f;
    jt.rotation[0] = 0.2f; jt.rotation[1] = -0.2f; jt.rotation[2] = 0.4f;
    jt.translation_limit_upper[0] = 1.0f;
    jt.translation_limit_lower[0] = -1.0f;
    jt.rotation_limit_upper[1] = 0.5f;
    jt.rotation_limit_lower[1] = -0.5f;
    jt.spring_translation[2] = 10.0f;
    jt.spring_rotation[2] = 20.0f;
    jt.max_distance = 6.5f;

    Check(commitPhys("rigid 17 + joint 12") == MMS_OK &&
          f.history.LastPublicationRequiresPhysicsReset() &&
          std::strcmp(rigids[0].name, "rigid_edit") == 0 &&
          rigids[0].boneIndex == 1 && rigids[0].group == 4 && rigids[0].noCollapse == 0x0F0F &&
          rigids[0].shape == 2 && rigids[0].size[1] == 1.5f && rigids[0].position[1] == -2.0f &&
          rigids[0].rotation[2] == 0.3f && rigids[0].mass == 5.0f && rigids[0].mode == 2 &&
          rigids[0].kinematicFlag == 1 && rigids[0].linearDamping == 0.4f &&
          rigids[0].angularDamping == 0.6f && rigids[0].restitution == 0.25f &&
          rigids[0].friction == 0.75f && rigids[0].invTransform[0] == 2.0f &&
          std::strcmp(joints[0].name, "joint_edit") == 0 &&
          joints[0].rigidA == 1 && joints[0].rigidB == 0 &&
          joints[0].position[0] == 0.5f && joints[0].rotation[2] == 0.4f &&
          joints[0].limits[0] == 1.0f && joints[0].limits[3] == -1.0f &&
          joints[0].limits[7] == 0.5f && joints[0].limits[10] == -0.5f &&
          joints[0].springs[2] == 10.0f && joints[0].springs[5] == 20.0f &&
          joints[0].radiusBound == 6.5f,
          "Round 16O MMDRigidBodyData 17 + MMDJointData 12 controlled write-back");
    Check(f.history.History(false) == MMS_OK &&
          std::strcmp(rigids[0].name, "rigid0") == 0 &&
          rigids[0].mass == 2.5f && rigids[0].linearDamping == 0.2f &&
          std::strcmp(joints[0].name, "joint0") == 0 &&
          joints[0].rigidA == 0 && joints[0].radiusBound == 4.0f,
          "Round 16O rigid & joint undo");
    Check(f.history.History(true) == MMS_OK &&
          rigids[0].mass == 5.0f && rigids[0].friction == 0.75f &&
          joints[0].rigidA == 1 && joints[0].radiusBound == 6.5f,
          "Round 16O rigid & joint redo");

    // Reject immutable body_serial/joint_index, out-of-range group/mass/rigidA, and stale host write.
    f.Refresh(true);
    f.ModelAt(1).rigid_bodies[0].body_serial = 99;
    Check(commitPhys("bad body_serial") == MMS_E_UNSUPPORTED, "reject immutable body_serial");
    f.Refresh(true);
    f.ModelAt(1).joints[0].joint_index = 12;
    Check(commitPhys("bad joint_index") == MMS_E_UNSUPPORTED, "reject immutable joint_index");
    f.Refresh(true);
    f.ModelAt(1).rigid_bodies[0].group = 16;
    Check(commitPhys("bad group") == MMS_E_ARGUMENT, "reject out-of-range rigid group");
    f.Refresh(true);
    f.ModelAt(1).joints[0].rigid_body_a_index = 5;
    Check(commitPhys("bad rigidA") == MMS_E_ARGUMENT, "reject out-of-range joint rigidA");
    f.Refresh(true);
    f.ModelAt(1).rigid_bodies[0].mass = 8.0f;
    rigids[0].mass = 3.0f;
    Check(commitPhys("stale rigid") == MMS_E_STALE, "reject stale rigid mutation");

    f.first.record->rigidTable = nullptr;
    f.first.record->rigidCount = 0;
    f.first.record->jointTable = nullptr;
    f.first.record->jointCount = 0;
    std::cout << "PASS Round 16O MMDRigidBodyData 17 + MMDJointData 12 controlled write-back, undo/redo & rejection\n";
}

void RootArrayMirrorHistory() {
    Scene f;
    f.app->GravityKeys() = mdl::KeyPoolCreate<mdl::GravityKey>(4);
    struct GravityGuard {
        MMDApp* app;
        SharedHistory* history;
        ~GravityGuard() {
            history->Reset();
            mdl::KeyPoolDestroy(app->GravityKeys());
            app->GravityKeys() = nullptr;
        }
    } guard{f.app.get(), &f.history};

    auto& g0 = f.app->GravityKeys()[0];
    g0.frame = 0; g0.previous = 0; g0.next = 0;
    g0.acceleration = 9.8f; g0.direction[0] = 0.0f; g0.direction[1] = -1.0f; g0.direction[2] = 0.0f;
    g0.noise = 0; g0.noiseEnabled = 0;

    // Seed baseline values for all 23 MMDMainData array/matrix/struct/mirror fields.
    f.app->state.toonEdgeTable[0] = 0.1f;
    f.app->state.cameraAttachmentBasis[0] = 1.0f;
    f.app->state.logFont[0] = 12;
    f.app->state.buf656632[0] = 0x11;
    f.app->state.uiTextRed = 0x10;
    f.app->state.uiTextGreen = 0x20;
    f.app->state.uiTextBlue = 0x30;
    f.app->state.themeColors[0] = 0x00445566u;
    f.app->state.projectedShadowDiffuseAlpha = 0.5f;
    f.app->state.projectedShadowAmbientIntensity = 0.2f;
    f.app->state.projectedShadowAmbientG = 0.2f;
    f.app->state.projectedShadowAmbientB = 0.2f;
    f.app->state.projectedShadowAmbientA = 1.0f;
    f.app->state.projectedShadowSpecularAlpha = 0.3f;
    std::strcpy(f.app->state.statusText, "ready");
    std::strcpy(reinterpret_cast<char*>(f.app->state.sjisOut), "base.pmm");
    f.app->LightViewProjection()._11 = 1.0f;
    f.app->WorldViewProjection()._22 = 1.0f;
    f.app->ViewRotationTransform()._33 = 1.0f;
    f.app->SavedPlacement().length = sizeof(WINDOWPLACEMENT);
    f.app->SavedPlacement().showCmd = SW_SHOWNORMAL;
    f.app->TimelineRangeFirstOffset() = 1;
    f.app->TimelineRangeFirstBase() = 2;
    f.app->TimelineRangeLastOffset() = 3;
    f.app->TimelineRangeLastBase() = 4;
    f.app->AccessoryApplyGate() = 0;
    f.app->FrameRangeStartFrame() = 0;
    f.app->MorphFrameShift() = 5;
    f.app->BlinkStartFrame() = 10;
    f.app->BlinkEndFrame() = 20;
    f.app->RotationDialogTemp(0) = 1.5f;
    f.app->ModelEdgeComboCursor(0) = 0;
    f.app->ModelEdgeComboCursor(1) = 1;
    f.app->ModelEdgeComboCursor(2) = 2;
    f.app->AviCodecSelection() = 0;

    auto commitRoot = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    // 1. All 23 MMDMainData array/matrix/struct/mirror fields write-back, undo, redo.
    f.Refresh();
    auto& root = f.Root();
    root.toon_color[0] = 0.75f;
    root.toon_color[29] = 0.25f;
    root.camera_base_matrix[0] = 2.0f;
    root.caption_font.lfHeight = 16;
    root.row_highlight[0][0] = 0xAA;
    root.row_highlight[99][1] = 0x55;
    root.ui_color_table[0] = RGB(0x12, 0x34, 0x56);
    root.ui_color_table[1] = 0x00AABBCCu;
    root.ui_material.Diffuse.a = 0.9f;
    root.ui_material.Ambient.r = 0.4f;
    root.ui_material.Ambient.g = 0.5f;
    root.ui_material.Ambient.b = 0.6f;
    root.ui_material.Ambient.a = 0.7f;
    root.ui_material.Specular.a = 0.8f;
    std::strcpy(root.message_text, "hello mms");
    std::strcpy(root.ansi_filename_buffer, "out.avi");
    root.mat_light_view_proj._11 = 3.0f;
    root.mat_world_view_proj._22 = 4.0f;
    root.mat_rotate._33 = 5.0f;
    root.saved_placement.showCmd = SW_SHOWMAXIMIZED;
    root.marquee_rect[0] = 10; root.marquee_rect[1] = 20; root.marquee_rect[2] = 30; root.marquee_rect[3] = 40;
    root.op_dirty = true;
    root.motion_range_start = 12;
    root.blink_dialog_value = 9;
    root.blink_start_frame = 30;
    root.blink_end_frame = 60;
    root.dialog_value_cache[0] = 45.0f;
    root.dialog_value_cache[6] = 2.5f;
    root.bone_combo_index = 4;
    root.morph_combo_index = 5;
    root.category_combo_index = 6;
    root.codec_combo_sel = 3;

    Check(commitRoot("root arrays and mirrors") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->state.toonEdgeTable[0] == 0.75f && f.app->state.toonEdgeTable[29] == 0.25f &&
          f.app->state.cameraAttachmentBasis[0] == 2.0f &&
          f.app->state.logFont[0] == 16 &&
          f.app->state.buf656632[0] == 0xAA && f.app->state.buf656632[199] == 0x55 &&
          f.app->state.uiTextRed == 0x12 && f.app->state.uiTextGreen == 0x34 && f.app->state.uiTextBlue == 0x56 &&
          f.app->state.themeColors[0] == 0x00AABBCCu &&
          f.app->state.projectedShadowDiffuseAlpha == 0.9f &&
          f.app->state.projectedShadowAmbientIntensity == 0.4f &&
          f.app->state.projectedShadowSpecularAlpha == 0.8f &&
          std::strcmp(f.app->state.statusText, "hello mms") == 0 &&
          std::strcmp(reinterpret_cast<const char*>(f.app->state.sjisOut), "out.avi") == 0 &&
          f.app->LightViewProjection()._11 == 3.0f &&
          f.app->WorldViewProjection()._22 == 4.0f &&
          f.app->ViewRotationTransform()._33 == 5.0f &&
          f.app->SavedPlacement().showCmd == SW_SHOWMAXIMIZED &&
          f.app->TimelineRangeFirstOffset() == 10 && f.app->TimelineRangeLastBase() == 40 &&
          f.app->AccessoryApplyGate() == 1 &&
          f.app->FrameRangeStartFrame() == 12 &&
          f.app->MorphFrameShift() == 9 &&
          f.app->BlinkStartFrame() == 30 && f.app->BlinkEndFrame() == 60 &&
          f.app->RotationDialogTemp(0) == 45.0f && f.app->RotationDialogTemp(6) == 2.5f &&
          f.app->ModelEdgeComboCursor(0) == 4 && f.app->ModelEdgeComboCursor(1) == 5 &&
          f.app->ModelEdgeComboCursor(2) == 6 &&
          f.app->AviCodecSelection() == 3,
          "all 23 MMDMainData array/matrix/struct/mirror fields committed");

    Check(f.history.History(false) == MMS_OK &&
          f.app->state.toonEdgeTable[0] == 0.1f &&
          f.app->state.cameraAttachmentBasis[0] == 1.0f &&
          f.app->state.logFont[0] == 12 &&
          f.app->state.buf656632[0] == 0x11 &&
          f.app->state.uiTextRed == 0x10 &&
          f.app->state.projectedShadowDiffuseAlpha == 0.5f &&
          std::strcmp(f.app->state.statusText, "ready") == 0 &&
          std::strcmp(reinterpret_cast<const char*>(f.app->state.sjisOut), "base.pmm") == 0 &&
          f.app->LightViewProjection()._11 == 1.0f &&
          f.app->WorldViewProjection()._22 == 1.0f &&
          f.app->ViewRotationTransform()._33 == 1.0f &&
          f.app->SavedPlacement().showCmd == SW_SHOWNORMAL &&
          f.app->TimelineRangeFirstOffset() == 1 &&
          f.app->AccessoryApplyGate() == 0 &&
          f.app->FrameRangeStartFrame() == 0 &&
          f.app->MorphFrameShift() == 5 &&
          f.app->BlinkStartFrame() == 10 && f.app->BlinkEndFrame() == 20 &&
          f.app->RotationDialogTemp(0) == 1.5f &&
          f.app->ModelEdgeComboCursor(0) == 0 &&
          f.app->AviCodecSelection() == 0,
          "all 23 MMDMainData array/matrix/struct/mirror fields undo");

    Check(f.history.History(true) == MMS_OK &&
          f.app->state.toonEdgeTable[0] == 0.75f &&
          std::strcmp(f.app->state.statusText, "hello mms") == 0 &&
          f.app->AviCodecSelection() == 3,
          "all 23 MMDMainData array/matrix/struct/mirror fields redo");

    // 2. Rejections: NaN, unterminated strings, negative frame/combo, stale mutation.
    f.Refresh();
    f.Root().toon_color[3] = std::numeric_limits<float>::quiet_NaN();
    Check(commitRoot("nan toon") == MMS_E_ARGUMENT, "reject NaN toon_color");
    f.Refresh();
    std::memset(f.Root().message_text, 'x', sizeof(f.Root().message_text));
    Check(commitRoot("unterminated message") == MMS_E_ARGUMENT, "reject unterminated message_text");
    f.Refresh();
    std::memset(f.Root().ansi_filename_buffer, 'y', sizeof(f.Root().ansi_filename_buffer));
    Check(commitRoot("unterminated filename") == MMS_E_ARGUMENT, "reject unterminated ansi_filename_buffer");
    f.Refresh();
    f.Root().motion_range_start = -1;
    Check(commitRoot("neg motion range") == MMS_E_ARGUMENT, "reject negative motion_range_start");
    f.Refresh();
    f.Root().codec_combo_sel = -2;
    Check(commitRoot("bad codec combo") == MMS_E_ARGUMENT, "reject invalid codec_combo_sel");
    f.Refresh();
    f.app->FrameRangeStartFrame() = 99;
    f.Root().motion_range_start = 42;
    Check(commitRoot("stale motion range") == MMS_E_STALE, "reject stale mirror write");

    // 3. Explicit MMDPhysicsKey (36B) 8-field write-back, undo, redo via gravity_keyframe_list.
    // Note: refs/mmd_plugin.h swaps next/prev names relative to mdl::GravityKey (+0x04=previous, +0x08=next);
    // verify the live pool write-back via GravityKeyFrameData layout offsets.
    static_assert(sizeof(mmp::MMDPhysicsKey) == sizeof(mdl::GravityKey));
    static_assert(offsetof(mmp::MMDPhysicsKey, frame) == offsetof(mdl::GravityKey, frame));
    static_assert(offsetof(mmp::MMDPhysicsKey, gravity_accel) == offsetof(mdl::GravityKey, acceleration));
    static_assert(offsetof(mmp::MMDPhysicsKey, gravity) == offsetof(mdl::GravityKey, direction));
    static_assert(offsetof(mmp::MMDPhysicsKey, gravity_noise) == offsetof(mdl::GravityKey, noise));
    static_assert(offsetof(mmp::MMDPhysicsKey, physics_enabled) == offsetof(mdl::GravityKey, noiseEnabled));
    static_assert(offsetof(mmp::MMDPhysicsKey, key_valid) == offsetof(mdl::GravityKey, selected));
    f.Refresh();
    auto& physKeys = f.Root().gravity_keyframe_list;
    physKeys[0].next_id = 1;
    physKeys[1].frame = 24;
    physKeys[1].prev_id = 0;
    physKeys[1].next_id = 0;
    physKeys[1].gravity = 14.7f;
    physKeys[1].dir_x = 0.2f; physKeys[1].dir_y = -0.8f; physKeys[1].dir_z = 0.3f;
    physKeys[1].noise_value = 3;
    physKeys[1].noise_enable = 1;
    physKeys[1].selected = 1;
    Check(commitRoot("MMDPhysicsKey insert") == MMS_OK &&
          f.history.LastPublicationRequiresPhysicsReset() &&
          f.app->GravityKeys()[0].next == 1 &&
          f.app->GravityKeys()[1].frame == 24 &&
          f.app->GravityKeys()[1].acceleration == 14.7f &&
          f.app->GravityKeys()[1].direction[0] == 0.2f &&
          f.app->GravityKeys()[1].direction[1] == -0.8f &&
          f.app->GravityKeys()[1].direction[2] == 0.3f &&
          f.app->GravityKeys()[1].noise == 3 &&
          f.app->GravityKeys()[1].noiseEnabled == 1 &&
          f.app->GravityKeys()[1].selected == 1,
          "MMDPhysicsKey 8-field write-back & physics reset");
    Check(f.history.History(false) == MMS_OK &&
          f.app->GravityKeys()[0].next == 0 &&
          f.app->GravityKeys()[1].frame == 0,
          "MMDPhysicsKey undo");
    Check(f.history.History(true) == MMS_OK &&
          f.app->GravityKeys()[1].frame == 24 &&
          f.app->GravityKeys()[1].acceleration == 14.7f,
          "MMDPhysicsKey redo");

    std::cout << "PASS Round 16P MMDMainData 23 array/matrix/struct/mirror + MMDPhysicsKey 8-field write-back, undo/redo & rejection\n";
}

void RuntimeMiscHistory() {
    Scene f;
    auto& s = f.app->state;
    s.directSoundAvailable = false;
    s.v32c = 1;
    s.playbackActive = false;
    s.viewportToolHovered = 2;
    s.viewToolDragOperation = 3;
    s.interactionDragMode = 4;
    s.viewportToolCenterX = 100;
    s.viewportToolCenterY = 200;
    s.selectedClipW = 1.25f;
    s.viewportToolOperation = 5;
    s.dragOriginX = 10;
    s.dragOriginY = 20;
    s.boneBoxStartX = 30;
    s.boneBoxStartY = 40;
    s.boneBoxSelectionActive = 0;
    s.spriteOverlayPrimitiveCount = 12;
    s.textOverlayPrimitiveCount = 24;
    s.lineOverlayPrimitiveCount = 36;
    s.viewportInputActive = false;
    s.separateWindowMouseSeen = false;
    s.selectionActiveLatch = false;
    s.b6568482 = false;
    s.mouseJumped = false;

    auto commitMisc = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    auto& r = f.Root();
    r.audio_init_ok = true;
    r.view_handle_state = 9;
    r.mouse_over_ui = 7;
    r.prev_gizmo_hover = 8;
    r.mouse_region = 6;
    r.selected_bone_screen_x = 320;
    r.selected_bone_screen_y = 240;
    r.camera_distance_abs = 15.5f;
    r.gizmo_hover_id = 11;
    r.bone_drag_anchor_x = 55;
    r.bone_drag_anchor_y = 66;
    r.select_rect_x = 77;
    r.select_rect_y = 88;
    r.dragging = 1;
    r.sprite_vertex_count = 120;
    r.hud_vertex_count = 240;
    r.line_vertex_count = 360;
    r.foreground_ok = true;
    r.mouse_moved = true;
    r.openni_tracking_prev = true;
    r.camera_bone_trace_clicked = true;
    r.mouse_warp_guard = true;

    Check(commitMisc("runtime misc commit") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          s.directSoundAvailable && s.v32c == 9 &&
          s.viewportToolHovered == 7 && s.viewToolDragOperation == 8 && s.interactionDragMode == 6 &&
          s.viewportToolCenterX == 320 && s.viewportToolCenterY == 240 && s.selectedClipW == 15.5f &&
          s.viewportToolOperation == 11 && s.dragOriginX == 55 && s.dragOriginY == 66 &&
          s.boneBoxStartX == 77 && s.boneBoxStartY == 88 && s.boneBoxSelectionActive == 1 &&
          s.spriteOverlayPrimitiveCount == 120 && s.textOverlayPrimitiveCount == 240 &&
          s.lineOverlayPrimitiveCount == 360 && s.viewportInputActive &&
          s.separateWindowMouseSeen && s.selectionActiveLatch && s.b6568482 && s.mouseJumped,
          "Round 16R all 23 MMDMainData runtime misc fields committed");

    Check(f.history.History(false) == MMS_OK &&
          !s.directSoundAvailable && s.v32c == 1 &&
          s.viewportToolHovered == 2 && s.selectedClipW == 1.25f &&
          s.spriteOverlayPrimitiveCount == 12 && s.textOverlayPrimitiveCount == 24 &&
          s.lineOverlayPrimitiveCount == 36 && !s.viewportInputActive && !s.mouseJumped,
          "Round 16R undo");

    Check(f.history.History(true) == MMS_OK &&
          s.directSoundAvailable && s.v32c == 9 && s.selectedClipW == 15.5f &&
          s.lineOverlayPrimitiveCount == 360 && s.mouseJumped,
          "Round 16R redo");

    // Rejections
    f.Refresh();
    f.Root().camera_distance_abs = std::numeric_limits<float>::quiet_NaN();
    Check(commitMisc("nan dist") == MMS_E_ARGUMENT, "reject NaN camera_distance_abs");
    f.Refresh();
    f.Root().sprite_vertex_count = -1;
    Check(commitMisc("neg sprite") == MMS_E_ARGUMENT, "reject negative sprite_vertex_count");
    f.Refresh();
    *reinterpret_cast<uint8_t*>(&f.Root().foreground_ok) = 2;
    Check(commitMisc("bad bool") == MMS_E_ARGUMENT, "reject invalid foreground_ok");
    f.Refresh();
    s.v32c = 99;
    f.Root().view_handle_state = 42;
    Check(commitMisc("stale misc") == MMS_E_STALE, "reject stale view_handle_state");

    std::cout << "PASS Round 16R MMDMainData 22 interaction/overlay/runtime scalars controlled write-back, undo/redo & rejection\n";
}

void RootMirror2History() {
    Scene f;
    auto& s = f.app->state;
    s.timeNowLow = 100;
    s.timeNowHigh = 0;
    s.playbackClockAnchorLow = 50;
    s.playbackClockAnchorHigh = 0;
    for (int i = 0; i < 7; ++i) s.playbackEnabledSnapshot[i] = 0;
    std::strcpy(reinterpret_cast<char*>(s.recentFile0), "r0.pmm");
    std::strcpy(reinterpret_cast<char*>(s.recentFile1), "r1.pmm");
    std::strcpy(reinterpret_cast<char*>(s.recentFile2), "r2.pmm");
    const uint32_t baseColor0 = 0x00112233u;
    std::memcpy(s.customColorTable, &baseColor0, sizeof(baseColor0));
    s.scrollCbSize = sizeof(SCROLLINFO);
    s.scrollFMask = SIF_ALL;
    s.scrollNMin = 0; s.scrollNMax = 100; s.scrollNPage = 10; s.scrollNPos = 5;
    s.timelineScrollNPage = 20; s.timelineScrollNPos = 3;
    std::wcscpy(f.app->AviOutputPath(), L"base.avi");
    std::wcscpy(f.app->CaptureSavePath(), L"base.png");
    std::wcscpy(f.app->PathWorkspace().projectDirectory, L"C:\\proj");
    std::wcscpy(f.app->PathWorkspace().executableDirectory, L"C:\\mmd");
    std::wcscpy(reinterpret_cast<wchar_t*>(f.app->PathWorkspace().scratch), L"base_out");
    std::wcscpy(f.app->PathWorkspace().resolvedPath, L"base_bg.avi");
    s.copiedBoneCount = 1;
    reinterpret_cast<int32_t*>(&s.clipboardCounts)[0] = 2;

    auto commitM2 = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    auto& r = f.Root();
    r.time_ms = 0x00000002000003E8ull;
    r.record_time_base_ms = 1234567890LL;
    r.ui_enabled_cache[0] = true;
    r.ui_enabled_cache[6] = true;
    std::strcpy(r.ansi_buf_0, "a0.pmm");
    std::strcpy(r.ansi_buf_1, "a1.pmm");
    std::strcpy(r.ansi_buf_2, "a2.pmm");
    r.custom_colors[0] = 0x00AABBCCu;
    r.custom_colors[15] = 0x00DDEEFFu;
    r.scrollinfo_list.nMax = 250;
    r.scrollinfo_list.nPos = 42;
    r.scrollinfo_frames.nPage = 30;
    r.scrollinfo_frames.nPos = 7;
    std::wcscpy(r.avi_output_path, L"new.avi");
    std::wcscpy(r.image_output_path, L"new.png");
    std::wcscpy(r.root_dir, L"D:\\proj");
    std::wcscpy(r.work_dir, L"D:\\mmd");
    std::wcscpy(r.last_output_path, L"new_out");
    std::wcscpy(r.avi_bg_filename, L"new_bg.avi");
    r.array_counts[0] = 5;
    r.array_counts[1] = 8;

    const uint32_t newColor0 = 0x00AABBCCu, newColor15 = 0x00DDEEFFu;
    uint32_t readColor0 = 0, readColor15 = 0;
    std::memcpy(&readColor0, s.customColorTable, sizeof(readColor0));
    std::memcpy(&readColor15, s.customColorTable + 15 * sizeof(uint32_t), sizeof(readColor15));
    Check(commitM2("root mirror2 commit") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          s.timeNowLow == 0x3E8u && s.timeNowHigh == 2u &&
          s.playbackClockAnchorLow == 1234567890u &&
          s.playbackEnabledSnapshot[0] == 1 && s.playbackEnabledSnapshot[6] == 1 &&
          std::strcmp(reinterpret_cast<const char*>(s.recentFile0), "a0.pmm") == 0 &&
          std::strcmp(reinterpret_cast<const char*>(s.recentFile1), "a1.pmm") == 0 &&
          std::strcmp(reinterpret_cast<const char*>(s.recentFile2), "a2.pmm") == 0 &&
          std::memcmp(s.customColorTable, &newColor0, sizeof(newColor0)) == 0 &&
          std::memcmp(reinterpret_cast<const unsigned char*>(&s.pad209) + 3 * sizeof(uint32_t), &newColor15, sizeof(newColor15)) == 0 &&
          s.scrollNMax == 250 && s.scrollNPos == 42 &&
          s.timelineScrollNPage == 30 && s.timelineScrollNPos == 7 &&
          std::wcscmp(f.app->AviOutputPath(), L"new.avi") == 0 &&
          std::wcscmp(f.app->CaptureSavePath(), L"new.png") == 0 &&
          std::wcscmp(f.app->PathWorkspace().projectDirectory, L"D:\\proj") == 0 &&
          std::wcscmp(f.app->PathWorkspace().executableDirectory, L"D:\\mmd") == 0 &&
          std::wcscmp(reinterpret_cast<const wchar_t*>(f.app->PathWorkspace().scratch), L"new_out") == 0 &&
          std::wcscmp(f.app->PathWorkspace().resolvedPath, L"new_bg.avi") == 0 &&
          s.copiedBoneCount == 5 && reinterpret_cast<const int32_t*>(&s.clipboardCounts)[0] == 8,
          "Round 16S all 16 MMDMainData mirror2 fields committed");

    Check(f.history.History(false) == MMS_OK &&
          s.timeNowLow == 100u && s.timeNowHigh == 0u &&
          s.playbackClockAnchorLow == 50u &&
          s.playbackEnabledSnapshot[0] == 0 &&
          std::strcmp(reinterpret_cast<const char*>(s.recentFile0), "r0.pmm") == 0 &&
          std::memcmp(s.customColorTable, &baseColor0, sizeof(baseColor0)) == 0 &&
          s.scrollNPos == 5 && s.timelineScrollNPos == 3 &&
          std::wcscmp(f.app->AviOutputPath(), L"base.avi") == 0 &&
          std::wcscmp(f.app->PathWorkspace().projectDirectory, L"C:\\proj") == 0 &&
          s.copiedBoneCount == 1 && reinterpret_cast<const int32_t*>(&s.clipboardCounts)[0] == 2,
          "Round 16S undo");

    Check(f.history.History(true) == MMS_OK &&
          s.timeNowHigh == 2u &&
          std::wcscmp(f.app->AviOutputPath(), L"new.avi") == 0 &&
          s.copiedBoneCount == 5,
          "Round 16S redo");

    // Rejections
    f.Refresh();
    std::memset(f.Root().ansi_buf_0, 'z', sizeof(f.Root().ansi_buf_0));
    Check(commitM2("unterm ansi") == MMS_E_ARGUMENT, "reject unterminated ansi_buf_0");
    f.Refresh();
    std::wmemset(f.Root().avi_output_path, L'w', 256);
    Check(commitM2("unterm wide") == MMS_E_ARGUMENT, "reject unterminated avi_output_path");
    f.Refresh();
    f.Root().array_counts[0] = -1;
    Check(commitM2("neg count") == MMS_E_ARGUMENT, "reject negative array_counts");
    f.Refresh();
    *reinterpret_cast<uint8_t*>(&f.Root().ui_enabled_cache[0]) = 2;
    Check(commitM2("bad ui bool") == MMS_E_ARGUMENT, "reject invalid ui_enabled_cache");
    f.Refresh();
    s.copiedBoneCount = 99;
    f.Root().array_counts[0] = 3;
    Check(commitM2("stale m2") == MMS_E_STALE, "reject stale mirror2 write");

    std::cout << "PASS Round 16S MMDMainData 16 mirror paths/scrollinfos/clock/recent buffers controlled write-back, undo/redo & rejection\n";
}

void KeyStateHistory() {
    Scene f;
    int32_t* live = &f.app->state.upKeyState;
    for (int i = 0; i < 45; ++i) live[i] = 0;

    auto commitKeys = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    int32_t* refKeys = &f.Root().key_up;
    for (int i = 0; i < 45; ++i) refKeys[i] = i % 4;
    Check(commitKeys("key states commit") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset(),
          "Round 16T all 45 key_* fields committed");
    for (int i = 0; i < 45; ++i)
        Check(live[i] == (i % 4), "Round 16T key state value matched");

    Check(f.history.History(false) == MMS_OK, "Round 16T undo");
    for (int i = 0; i < 45; ++i)
        Check(live[i] == 0, "Round 16T undo restored zero");

    Check(f.history.History(true) == MMS_OK, "Round 16T redo");
    Check(live[0] == 0 && live[1] == 1 && live[2] == 2 && live[3] == 3 && live[44] == 0,
          "Round 16T redo restored values");

    f.Refresh();
    f.Root().key_up = 4;
    Check(commitKeys("bad key state") == MMS_E_ARGUMENT, "reject out-of-range key state");
    f.Refresh();
    f.Root().key_alt = -1;
    Check(commitKeys("neg key state") == MMS_E_ARGUMENT, "reject negative key state");
    f.Refresh();
    live[5] = 2;
    f.Root().key_space = 3;
    Check(commitKeys("stale key state") == MMS_E_STALE, "reject stale key state");

    std::cout << "PASS Round 16T MMDMainData 45 key_* input states controlled write-back, undo/redo & rejection\n";
}

void UiLatchHistory() {
    Scene f;
    auto& s = f.app->state;
    s.sidebarResizeDragging = false;
    s.fullscreenMode = false;
    s.a06B4 = false;
    s.a06B5 = false;
    s.a06B6 = false;

    auto commitLatch = [&](const char* label) -> MmsResult {
        f.Capture();
        std::shared_ptr<HistoryChange> change;
        const auto plan = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (plan != MMS_OK) return plan;
        if (!change) return MMS_OK;
        std::unique_ptr<SharedHistory::NativeTransaction> tx;
        const auto prep = f.history.PrepareNative(label, change, tx, SharedHistory::NativeIntent::ExplicitCommit);
        if (prep != MMS_OK) return prep;
        return f.history.CommitNative(std::move(tx));
    };

    f.Refresh();
    auto& r = f.Root();
    r.view_splitter_drag = true;
    r.fullscreen_active = true;
    r.warp_ignore_y = true;
    r.warp_ignore_x = true;
    r.warp_ignore_x_rect = true;

    Check(commitLatch("ui latch commit") == MMS_OK &&
          !f.history.LastPublicationRequiresPhysicsReset() &&
          s.sidebarResizeDragging && s.fullscreenMode && s.a06B4 && s.a06B5 && s.a06B6,
          "Round 16U all 5 ui latch flags committed");
    Check(f.history.History(false) == MMS_OK &&
          !s.sidebarResizeDragging && !s.fullscreenMode && !s.a06B4 && !s.a06B5 && !s.a06B6,
          "Round 16U undo");
    Check(f.history.History(true) == MMS_OK &&
          s.sidebarResizeDragging && s.fullscreenMode && s.a06B4 && s.a06B5 && s.a06B6,
          "Round 16U redo");

    f.Refresh();
    *reinterpret_cast<uint8_t*>(&f.Root().fullscreen_active) = 2;
    Check(commitLatch("bad latch") == MMS_E_ARGUMENT, "reject invalid fullscreen_active bool");
    f.Refresh();
    s.a06B4 = false;
    f.Root().warp_ignore_y = false;
    Check(commitLatch("stale latch") == MMS_E_STALE, "reject stale warp_ignore_y");

    std::cout << "PASS Round 16U MMDMainData 5 UI/fullscreen/warp latch flags controlled write-back, undo/redo & rejection\n";
}
void DisjointRebaseAndArbiterChecks() {
    Scene f;
    f.Refresh();
    // Capture plugin A edit (changes only fullscreen_active).
    f.Root().fullscreen_active = true;
    auto editA = f.view->CaptureEdits();
    // Restore baseline byte without bumping epoch_, simulating another writer
    // modifying a disjoint field (warp_ignore_y) against the same baseline.
    f.Root().fullscreen_active = false;
    f.Root().warp_ignore_y = true;
    // Strict IsCurrent rejects because block 0 changed, whereas disjoint rebase succeeds.
    Check(!f.view->IsCurrent(editA), "strict IsCurrent rejects unrelated byte change");
    std::vector<LegacySceneByteConflict> conflicts;
    Check(f.view->CheckDisjointRebase(editA, &conflicts) && conflicts.empty(),
          "disjoint byte-span check allows non-overlapping edits");
    Check(f.view->ApplyDisjointRebase(editA, &conflicts), "disjoint rebase applies editA");
    Check(f.Root().fullscreen_active && f.Root().warp_ignore_y,
          "disjoint rebase preserves both plugin A and plugin B fields");

    // Overlapping diverging edit returns exact conflict offset and byte length.
    f.Refresh();
    f.Root().fullscreen_active = true;
    auto editC = f.view->CaptureEdits();
    // Mutate fullscreen_active to a different non-baseline value directly in live view.
    *reinterpret_cast<uint8_t*>(&f.Root().fullscreen_active) = 2;
    Check(!f.view->CheckDisjointRebase(editC, &conflicts) && conflicts.size() == 1 &&
          conflicts[0].allocationIndex == 0 && conflicts[0].bytes == 1,
          "overlapping diverging edit reports exact conflict span");
    // Convergent edit (same target value) produces no conflict.
    f.Root().fullscreen_active = true;
    Check(f.view->CheckDisjointRebase(editC, &conflicts) && conflicts.empty(),
          "convergent identical write produces no conflict");

    // Layer stack attribution and unload isolation.
    LegacyLayerStack<float> stack;
    stack.Set({"plugin.a", 1, 10, 1}, 2.0f);
    stack.Set({"plugin.b", 1, 20, 2}, 3.0f);
    auto sum = [](float acc, float delta, const LegacyWriterIdentity&) { return acc + delta; };
    Check(stack.Compose(10.0f, sum) == 15.0f, "layer stack composes all layers");
    Check(stack.RemovePlugin("plugin.a", 1) == 1, "unload removes only plugin.a layer");
    Check(stack.Compose(10.0f, sum) == 13.0f, "remaining plugin.b layer preserved after unload");

    // Business-key merger: distinct frames/channels merge; same key conflicts under FirstWriteWins.
    auto sameFloat = [](float a, float b) { return a == b; };
    LegacyBusinessKeyMerger<float, decltype(sameFloat)> merger{{}, sameFloat};
    LegacyBusinessKeyConflict bkConflict{};
    Check(merger.Apply({1, 10, 0}, {"plugin.a", 1, 1, 0}, 1.0f, LegacyConflictPolicy::FirstWriteWins), "insert frame 10 ch 0");
    Check(merger.Apply({1, 10, 1}, {"plugin.b", 1, 2, 0}, 2.0f, LegacyConflictPolicy::FirstWriteWins), "same frame diff channel merges");
    Check(merger.Apply({1, 20, 0}, {"plugin.b", 1, 3, 0}, 3.0f, LegacyConflictPolicy::FirstWriteWins), "diff frame merges");
    Check(!merger.Apply({1, 10, 0}, {"plugin.b", 1, 4, 0}, 9.0f, LegacyConflictPolicy::FirstWriteWins, &bkConflict) &&
          bkConflict.key.trackId == 1 && bkConflict.key.frame == 10 && bkConflict.key.channel == 0 &&
          bkConflict.existingWriter.pluginId == "plugin.a" && bkConflict.incomingWriter.pluginId == "plugin.b",
          "FirstWriteWins reports diagnostic business-key conflict");
    Check(merger.Apply({1, 10, 0}, {"plugin.b", 1, 4, 0}, 9.0f, LegacyConflictPolicy::LastWriteWins),
          "LastWriteWins allows explicit override");
    std::cout << "PASS Disjoint rebase, conflict diagnostics, ordered layer unload & business-key merge\n";
}
}
void NavWritebackChecks() {
    Scene f;
    f.app->state.optflag[0] = 0;
    f.app->state.slotIdx = 0;
    f.app->state.currentFrame = 12;
    f.app->state.timelineStartFrame = 0;
    const auto undoBefore = f.history.UndoCount();
    const auto redoBefore = f.history.RedoCount();

    auto runDecode = [&](auto mutate, LegacyNavWriteback& out) -> MmsResult {
        f.Refresh();
        mutate(f.Root());
        f.Capture();
        return DecodeLegacyNavWriteback(*f.edits, out);
    };

    // Valid camera_mode, select_model, currentFrame, timelineStartFrame update without SharedHistory.
    LegacyNavWriteback nav{};
    Check(runDecode([](auto& r) {
        r.camera_mode = true;
        r.select_model = 1;
        r.now_frame = 42;
        r.view_left_frame = 10;
    }, nav) == MMS_OK && nav.hasCameraMode && nav.cameraMode == 1u &&
          nav.hasSelectModel && nav.selectModel == 1u &&
          nav.hasCurrentFrame && nav.currentFrame == 42 &&
          nav.hasViewLeftFrame && nav.viewLeftFrame == 10,
          "nav writeback decodes all 4 Batch-1 fields");
    int dummyModel = 0;
    f.app->state.modelSlots[1] = &dummyModel;
    Check(ApplyLegacyNavWriteback(*f.app, nav) == MMS_OK &&
          f.app->state.optflag[0] == 1 && f.app->state.slotIdx == 1 &&
          f.app->state.currentFrame == 42 && f.app->state.timelineStartFrame == 10 &&
          f.history.UndoCount() == undoBefore && f.history.RedoCount() == redoBefore,
          "nav writeback applies without polluting SharedHistory");
    f.app->state.modelSlots[1] = nullptr;

    // Reject out-of-range camera_mode (> 1), select_model (>= kLegacyNavMaxModelSlot), empty slot, and frame bounds.
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, optflag)] = 2;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT, "reject camera_mode == 2");
    }
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, slotIdx)] = 255;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT, "reject slotIdx == 255");
    }
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        // Edit padding byte pad54 immediately after 1-byte slotIdx must be rejected as unsupported.
        rawRoot[offsetof(MMDAppState, pad54)] ^= 0x1;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_UNSUPPORTED, "reject pad54 byte edit");
    }
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t badFrame = kLegacyNavMaxFrame + 1;
        std::memcpy(rawRoot + offsetof(MMDAppState, currentFrame), &badFrame, sizeof(badFrame));
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT, "reject out-of-range currentFrame");
    }
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t okFrame = 99;
        std::memcpy(rawRoot + offsetof(MMDAppState, currentFrame), &okFrame, sizeof(okFrame));
        rawRoot[offsetof(MMDAppState, wireframeRenderingEnabled)] ^= 1;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_UNSUPPORTED, "reject mixed nav + scene edit");
    }

    // Reject empty model slot and active playback in ApplyLegacyNavWriteback.
    LegacyNavWriteback emptySlot{};
    emptySlot.hasSelectModel = true;
    emptySlot.selectModel = 10;
    f.app->state.modelSlots[10] = nullptr;
    Check(ApplyLegacyNavWriteback(*f.app, emptySlot) == MMS_E_ARGUMENT, "reject empty model slot");

    LegacyNavWriteback frameOnly{};
    frameOnly.hasCurrentFrame = true;
    frameOnly.currentFrame = 77;
    f.app->state.playbackActive = 1;
    Check(ApplyLegacyNavWriteback(*f.app, frameOnly) == MMS_E_NOT_READY &&
          f.app->state.currentFrame == 42,
          "reject nav writeback during playback");
    f.app->state.playbackActive = 0;

    // select_bone_type (editMode): valid switch in model mode, reject TOOL_DRAG / unknown, conflict in camera mode.
    f.app->state.optflag[0] = 0;
    f.app->state.editMode = 2;
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t rotateMode = 3;
        std::memcpy(rawRoot + offsetof(MMDAppState, editMode), &rotateMode, sizeof(rotateMode));
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_OK && nav.hasEditMode && nav.editMode == 3,
              "nav writeback decodes valid select_bone_type (ROTATE)");
    }
    Check(ApplyLegacyNavWriteback(*f.app, nav) == MMS_OK && f.app->state.editMode == 3 &&
          f.history.UndoCount() == undoBefore && f.history.RedoCount() == redoBefore,
          "nav writeback applies select_bone_type without polluting SharedHistory");
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t toolDrag = 5;
        std::memcpy(rawRoot + offsetof(MMDAppState, editMode), &toolDrag, sizeof(toolDrag));
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT, "reject TOOL_DRAG editMode");
    }
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t badMode = 7;
        std::memcpy(rawRoot + offsetof(MMDAppState, editMode), &badMode, sizeof(badMode));
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT, "reject unknown editMode == 7");
    }
    f.app->state.optflag[0] = 1;
    f.app->state.editMode = 2;
    LegacyNavWriteback rotateOnly{};
    rotateOnly.hasEditMode = true;
    rotateOnly.editMode = 3;
    Check(ApplyLegacyNavWriteback(*f.app, rotateOnly) == MMS_E_CONFLICT && f.app->state.editMode == 2,
          "reject non-NONE editMode in camera mode");

    // select_object (selectedObjectSlot): 1-byte index into objectSlots[255]; reject 255, pad115, empty slot.
    f.app->state.selectedObjectSlot = 0;
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, selectedObjectSlot)] = 2;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_OK && nav.hasSelectObject && nav.selectObject == 2u,
              "nav writeback decodes valid select_object");
    }
    int dummyObj = 0;
    f.app->state.objectSlots[2] = &dummyObj;
    Check(ApplyLegacyNavWriteback(*f.app, nav) == MMS_OK && f.app->state.selectedObjectSlot == 2u &&
          f.history.UndoCount() == undoBefore && f.history.RedoCount() == redoBefore,
          "nav writeback applies select_object without polluting SharedHistory");
    f.app->state.objectSlots[2] = nullptr;
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, selectedObjectSlot)] = 255;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT, "reject selectedObjectSlot == 255");
    }
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, pad115)] ^= 0x1;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_UNSUPPORTED, "reject pad115 byte edit");
    }
    LegacyNavWriteback emptyObj{};
    emptyObj.hasSelectObject = true;
    emptyObj.selectObject = 7;
    f.app->state.objectSlots[7] = nullptr;
    Check(ApplyLegacyNavWriteback(*f.app, emptyObj) == MMS_E_ARGUMENT &&
          f.app->state.selectedObjectSlot == 2u,
          "reject empty object slot");

    // object_list_scroll (displayObjectListScrollPosition): 4-byte int32_t clamped to [0, max(0, count-1)].
    f.app->state.displayObjectListMatchCount = 5;
    f.app->state.displayObjectListScrollPosition = 0;
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t scroll = 3;
        std::memcpy(rawRoot + offsetof(MMDAppState, displayObjectListScrollPosition), &scroll, sizeof(scroll));
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_OK &&
              nav.hasObjectListScroll && nav.objectListScroll == 3,
              "nav writeback decodes valid object_list_scroll");
    }
    Check(ApplyLegacyNavWriteback(*f.app, nav) == MMS_OK &&
          f.app->state.displayObjectListScrollPosition == 3 &&
          f.history.UndoCount() == undoBefore && f.history.RedoCount() == redoBefore,
          "nav writeback applies object_list_scroll without polluting SharedHistory");
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        const std::int32_t negScroll = -1;
        std::memcpy(rawRoot + offsetof(MMDAppState, displayObjectListScrollPosition), &negScroll, sizeof(negScroll));
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT,
              "reject negative object_list_scroll");
    }
    LegacyNavWriteback outOfRangeScroll{};
    outOfRangeScroll.hasObjectListScroll = true;
    outOfRangeScroll.objectListScroll = 5;
    Check(ApplyLegacyNavWriteback(*f.app, outOfRangeScroll) == MMS_E_ARGUMENT &&
          f.app->state.displayObjectListScrollPosition == 3,
          "reject object_list_scroll >= match count");

    // camera/light/selfshadow/gravity_row_enabled (globalTrackSelected[0..3]): 4 x 1-byte booleans (0/1).
    for (std::size_t k = 0; k < 4u; ++k) f.app->state.globalTrackSelected[k] = 0;
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, globalTrackSelected) + 0] = 1;
        rawRoot[offsetof(MMDAppState, globalTrackSelected) + 2] = 1;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_OK &&
              nav.hasGlobalTrackSelected[0] && nav.globalTrackSelected[0] == 1u &&
              !nav.hasGlobalTrackSelected[1] &&
              nav.hasGlobalTrackSelected[2] && nav.globalTrackSelected[2] == 1u &&
              !nav.hasGlobalTrackSelected[3],
              "nav writeback decodes valid globalTrackSelected bytes");
    }
    Check(ApplyLegacyNavWriteback(*f.app, nav) == MMS_OK &&
          f.app->state.globalTrackSelected[0] == 1u &&
          f.app->state.globalTrackSelected[1] == 0u &&
          f.app->state.globalTrackSelected[2] == 1u &&
          f.app->state.globalTrackSelected[3] == 0u &&
          f.history.UndoCount() == undoBefore && f.history.RedoCount() == redoBefore,
          "nav writeback applies globalTrackSelected without polluting SharedHistory");
    f.Refresh();
    {
        auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
        rawRoot[offsetof(MMDAppState, globalTrackSelected) + 3] = 2;
        f.Capture();
        Check(DecodeLegacyNavWriteback(*f.edits, nav) == MMS_E_ARGUMENT,
              "reject globalTrackSelected byte > 1");
    }
    f.app->state.playbackActive = 0;

    // Batch-2 authored field: physics_mode (playbackPhysicsMode, 4-byte int32_t in 0..3) via SharedHistory.
    {
        const std::int32_t origMode = f.app->state.playbackPhysicsMode;
        f.app->state.playbackPhysicsMode = 0;
        f.Refresh();
        std::int32_t decodedMode = -1;
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t target = 2;
            std::memcpy(rawRoot + offsetof(MMDAppState, playbackPhysicsMode), &target, sizeof(target));
            f.Capture();
            Check(DecodeLegacyPhysicsModeWriteback(*f.edits, decodedMode) == MMS_OK && decodedMode == 2,
                  "physics_mode writeback decodes valid mode 2");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t bad = 4;
            std::memcpy(rawRoot + offsetof(MMDAppState, playbackPhysicsMode), &bad, sizeof(bad));
            f.Capture();
            Check(DecodeLegacyPhysicsModeWriteback(*f.edits, decodedMode) == MMS_E_ARGUMENT,
                  "physics_mode writeback rejects mode > 3");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t neg = -1;
            std::memcpy(rawRoot + offsetof(MMDAppState, playbackPhysicsMode), &neg, sizeof(neg));
            f.Capture();
            Check(DecodeLegacyPhysicsModeWriteback(*f.edits, decodedMode) == MMS_E_ARGUMENT,
                  "physics_mode writeback rejects mode < 0");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t target = 1;
            std::memcpy(rawRoot + offsetof(MMDAppState, playbackPhysicsMode), &target, sizeof(target));
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyPhysicsModeWriteback(*f.edits, decodedMode) == MMS_E_UNSUPPORTED,
                  "physics_mode writeback rejects mixed edit");
        }
        // Verify SharedHistory commit/undo/redo path via PlanPhysicsMode.
        std::shared_ptr<HistoryChange> pmChange;
        const auto pmUndoBefore = f.history.UndoCount();
        Check(PlanPhysicsMode(*f.app, 1, pmChange) == MMS_OK && pmChange != nullptr,
              "PlanPhysicsMode produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> pmTx;
        Check(f.history.PrepareNative({"Legacy physics mode", HistoryKind::Scene},
                  pmChange, pmTx, SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(pmTx)) == MMS_OK &&
              f.app->state.playbackPhysicsMode == 1 &&
              f.history.UndoCount() == pmUndoBefore + 1,
              "physics_mode commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->state.playbackPhysicsMode == 0 &&
              f.history.UndoCount() == pmUndoBefore && f.history.RedoCount() == 1,
              "physics_mode undo restores previous mode");
        Check(f.history.History(true) == MMS_OK &&
              f.app->state.playbackPhysicsMode == 1 &&
              f.history.UndoCount() == pmUndoBefore + 1 && !f.history.RedoCount(),
              "physics_mode redo reapplies new mode");
        f.app->state.playbackPhysicsMode = origMode;
    }

    // Batch-2 authored field: menu_11d_flag (floorVisible, 1-byte bool 0/1) via PlanFloor / SharedHistory.
    {
        const unsigned char origFloor = f.app->state.floorVisible;
        f.app->state.floorVisible = 0;
        f.Refresh();
        bool decodedFloor = false;
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, floorVisible)] = 1;
            f.Capture();
            Check(DecodeLegacyFloorWriteback(*f.edits, decodedFloor) == MMS_OK && decodedFloor,
                  "floorVisible writeback decodes valid 1");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, floorVisible)] = 2;
            f.Capture();
            Check(DecodeLegacyFloorWriteback(*f.edits, decodedFloor) == MMS_E_ARGUMENT,
                  "floorVisible writeback rejects value > 1");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, floorVisible)] = 1;
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyFloorWriteback(*f.edits, decodedFloor) == MMS_E_UNSUPPORTED,
                  "floorVisible writeback rejects mixed edit");
        }
        f.app->state.floorVisible = origFloor;
    }

    // Batch-2 authored display flags (show_axis/ground_shadow/transparency/black_background) via PlanProjectDisplayFlag.
    {
        const unsigned char origGrid = f.app->state.groundGridEnabled;
        const unsigned char origShadow = f.app->state.groundShadowEnabled;
        const unsigned char origTrans = f.app->state.projectedShadowBlendEnabled;
        const unsigned char origBlack = f.app->state.blackBackgroundEnabled;
        f.app->state.groundGridEnabled = 0;
        f.app->state.groundShadowEnabled = 0;
        f.app->state.projectedShadowBlendEnabled = 0;
        f.app->state.blackBackgroundEnabled = 0;
        const std::size_t flagOffsets[4] = {
            offsetof(MMDAppState, groundGridEnabled),
            offsetof(MMDAppState, groundShadowEnabled),
            offsetof(MMDAppState, projectedShadowBlendEnabled),
            offsetof(MMDAppState, blackBackgroundEnabled),
        };
        for (unsigned k = 0; k < 4u; ++k) {
            f.Refresh();
            unsigned df = 99; bool en = false;
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[flagOffsets[k]] = 1;
            f.Capture();
            Check(DecodeLegacyDisplayFlagWriteback(*f.edits, df, en) == MMS_OK && df == k && en,
                  "display flag writeback decodes single valid flag");
        }
        f.Refresh();
        {
            unsigned df = 99; bool en = false;
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, blackBackgroundEnabled)] = 2;
            f.Capture();
            Check(DecodeLegacyDisplayFlagWriteback(*f.edits, df, en) == MMS_E_ARGUMENT,
                  "display flag writeback rejects value > 1");
        }
        f.Refresh();
        {
            unsigned df = 99; bool en = false;
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, groundGridEnabled)] = 1;
            rawRoot[offsetof(MMDAppState, groundShadowEnabled)] = 1;
            f.Capture();
            Check(DecodeLegacyDisplayFlagWriteback(*f.edits, df, en) == MMS_E_UNSUPPORTED,
                  "display flag writeback rejects multi-flag edit");
        }
        f.Refresh();
        {
            unsigned df = 99; bool en = false;
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, groundGridEnabled)] = 1;
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyDisplayFlagWriteback(*f.edits, df, en) == MMS_E_UNSUPPORTED,
                  "display flag writeback rejects mixed edit");
        }
        // Verify SharedHistory commit/undo/redo path via PlanProjectDisplayFlag (black_background = field 3).
        std::shared_ptr<HistoryChange> dfChange;
        const auto dfUndoBefore = f.history.UndoCount();
        Check(PlanProjectDisplayFlag(*f.app, 3, true, dfChange) == MMS_OK && dfChange != nullptr,
              "PlanProjectDisplayFlag produces a history change for black_background");
        std::unique_ptr<SharedHistory::NativeTransaction> dfTx;
        Check(f.history.PrepareNative(kBlackBackgroundHistoryLabel, dfChange, dfTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(dfTx)) == MMS_OK &&
              f.app->state.blackBackgroundEnabled == 1 &&
              f.history.UndoCount() == dfUndoBefore + 1,
              "black_background commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->state.blackBackgroundEnabled == 0 &&
              f.history.UndoCount() == dfUndoBefore && f.history.RedoCount() == 1,
              "black_background undo restores previous value");
        Check(f.history.History(true) == MMS_OK &&
              f.app->state.blackBackgroundEnabled == 1 &&
              f.history.UndoCount() == dfUndoBefore + 1 && !f.history.RedoCount(),
              "black_background redo reapplies new value");
        f.app->state.groundGridEnabled = origGrid;
        f.app->state.groundShadowEnabled = origShadow;
        f.app->state.projectedShadowBlendEnabled = origTrans;
        f.app->state.blackBackgroundEnabled = origBlack;
    }

    // Batch-2 authored self_shadow_mode (MMDAppState::selfShadowMode, 4-byte int32_t in 0..2) via PlanSelfShadowMode.
    {
        f.app->ShadowKeys() = mdl::KeyPoolCreate<mdl::SelfShadowKey>(4);
        struct ShadowPoolGuard {
            MMDApp* app;
            SharedHistory* history;
            ~ShadowPoolGuard() {
                history->Reset();
                mdl::KeyPoolDestroy(app->ShadowKeys());
                app->ShadowKeys() = nullptr;
            }
        } shadowGuard{f.app.get(), &f.history};
        const std::int32_t origShadowMode = f.app->state.selfShadowMode;
        const float origShadowDistance = f.app->ShadowDistance();
        f.app->state.selfShadowMode = 0;
        f.app->ShadowDistance() = 0.01125f;
        f.Refresh();
        std::int32_t decodedMode = -1;
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t target = 2;
            std::memcpy(rawRoot + offsetof(MMDAppState, selfShadowMode), &target, sizeof(target));
            f.Capture();
            Check(DecodeLegacySelfShadowModeWriteback(*f.edits, decodedMode) == MMS_OK && decodedMode == 2,
                  "self_shadow_mode writeback decodes valid mode 2");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t bad = 3;
            std::memcpy(rawRoot + offsetof(MMDAppState, selfShadowMode), &bad, sizeof(bad));
            f.Capture();
            Check(DecodeLegacySelfShadowModeWriteback(*f.edits, decodedMode) == MMS_E_ARGUMENT,
                  "self_shadow_mode writeback rejects mode > 2");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t neg = -1;
            std::memcpy(rawRoot + offsetof(MMDAppState, selfShadowMode), &neg, sizeof(neg));
            f.Capture();
            Check(DecodeLegacySelfShadowModeWriteback(*f.edits, decodedMode) == MMS_E_ARGUMENT,
                  "self_shadow_mode writeback rejects mode < 0");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const std::int32_t target = 1;
            std::memcpy(rawRoot + offsetof(MMDAppState, selfShadowMode), &target, sizeof(target));
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacySelfShadowModeWriteback(*f.edits, decodedMode) == MMS_E_UNSUPPORTED,
                  "self_shadow_mode writeback rejects mixed edit");
        }
        // Verify SharedHistory commit/undo/redo path via PlanSelfShadowMode.
        std::shared_ptr<HistoryChange> smChange;
        const auto smUndoBefore = f.history.UndoCount();
        Check(PlanSelfShadowMode(*f.app, 2, smChange) == MMS_OK && smChange != nullptr,
              "PlanSelfShadowMode produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> smTx;
        Check(f.history.PrepareNative(kShadowModeHistoryLabel, smChange, smTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(smTx)) == MMS_OK &&
              f.app->state.selfShadowMode == 2 &&
              f.history.UndoCount() == smUndoBefore + 1,
              "self_shadow_mode commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->state.selfShadowMode == 0 &&
              f.history.UndoCount() == smUndoBefore && f.history.RedoCount() == 1,
              "self_shadow_mode undo restores previous mode");
        Check(f.history.History(true) == MMS_OK &&
              f.app->state.selfShadowMode == 2 &&
              f.history.UndoCount() == smUndoBefore + 1 && !f.history.RedoCount(),
              "self_shadow_mode redo reapplies new mode");
        f.app->state.selfShadowMode = origShadowMode;

        // Batch-2 authored self_shadow_param (MMDAppState::physicsInterval / ShadowDistance, finite float).
        f.app->ShadowDistance() = 0.01125f;
        f.Refresh();
        float decodedDist = 0.0f;
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float target = 0.025f;
            std::memcpy(rawRoot + offsetof(MMDAppState, physicsInterval), &target, sizeof(target));
            f.Capture();
            Check(DecodeLegacySelfShadowDistanceWriteback(*f.edits, decodedDist) == MMS_OK &&
                  decodedDist == 0.025f,
                  "self_shadow_param writeback decodes valid finite distance");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float nanVal = std::numeric_limits<float>::quiet_NaN();
            std::memcpy(rawRoot + offsetof(MMDAppState, physicsInterval), &nanVal, sizeof(nanVal));
            f.Capture();
            Check(DecodeLegacySelfShadowDistanceWriteback(*f.edits, decodedDist) == MMS_E_ARGUMENT,
                  "self_shadow_param writeback rejects NaN");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float infVal = std::numeric_limits<float>::infinity();
            std::memcpy(rawRoot + offsetof(MMDAppState, physicsInterval), &infVal, sizeof(infVal));
            f.Capture();
            Check(DecodeLegacySelfShadowDistanceWriteback(*f.edits, decodedDist) == MMS_E_ARGUMENT,
                  "self_shadow_param writeback rejects infinity");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float target = 0.025f;
            std::memcpy(rawRoot + offsetof(MMDAppState, physicsInterval), &target, sizeof(target));
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacySelfShadowDistanceWriteback(*f.edits, decodedDist) == MMS_E_UNSUPPORTED,
                  "self_shadow_param writeback rejects mixed edit");
        }
        std::shared_ptr<HistoryChange> sdChange;
        const auto sdUndoBefore = f.history.UndoCount();
        Check(PlanSelfShadowDistance(*f.app, 0.01125f, sdChange) == MMS_OK && sdChange == nullptr,
              "PlanSelfShadowDistance is no-op for unchanged value");
        Check(PlanSelfShadowDistance(*f.app, 0.025f, sdChange) == MMS_OK && sdChange != nullptr,
              "PlanSelfShadowDistance produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> sdTx;
        Check(f.history.PrepareNative(kShadowDistanceHistoryLabel, sdChange, sdTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(sdTx)) == MMS_OK &&
              f.app->ShadowDistance() == 0.025f &&
              f.history.UndoCount() == sdUndoBefore + 1,
              "self_shadow_param commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->ShadowDistance() == 0.01125f &&
              f.history.UndoCount() == sdUndoBefore && f.history.RedoCount() == 1,
              "self_shadow_param undo restores previous distance");
        Check(f.history.History(true) == MMS_OK &&
              f.app->ShadowDistance() == 0.025f &&
              f.history.UndoCount() == sdUndoBefore + 1 && !f.history.RedoCount(),
              "self_shadow_param redo reapplies new distance");
        f.app->ShadowDistance() = origShadowDistance;
    }

    // Batch-2 authored is_orthographic (MMDAppState::cameraPerspective) and fov (MMDAppState::cameraFov)
    // via PlanCameraProjection / PlanCameraFov reusing CameraProjectionChange.
    {
        const unsigned char origPersp = f.app->state.cameraPerspective;
        const float origFov = f.app->state.cameraFov;
        f.app->state.cameraPerspective = 0;
        f.app->state.cameraFov = 30.0f;

        f.Refresh();
        bool decodedOrtho = false;
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, cameraPerspective)] = 1;
            f.Capture();
            Check(DecodeLegacyCameraProjectionWriteback(*f.edits, decodedOrtho) == MMS_OK && decodedOrtho,
                  "is_orthographic writeback decodes valid 1");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, cameraPerspective)] = 2;
            f.Capture();
            Check(DecodeLegacyCameraProjectionWriteback(*f.edits, decodedOrtho) == MMS_E_ARGUMENT,
                  "is_orthographic writeback rejects value > 1");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, cameraPerspective)] = 1;
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyCameraProjectionWriteback(*f.edits, decodedOrtho) == MMS_E_UNSUPPORTED,
                  "is_orthographic writeback rejects mixed edit");
        }
        std::shared_ptr<HistoryChange> cpChange;
        const auto cpUndoBefore = f.history.UndoCount();
        Check(PlanCameraProjection(*f.app, false, cpChange) == MMS_OK && cpChange == nullptr,
              "PlanCameraProjection is no-op for unchanged value");
        Check(PlanCameraProjection(*f.app, true, cpChange) == MMS_OK && cpChange != nullptr,
              "PlanCameraProjection produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> cpTx;
        Check(f.history.PrepareNative(kCameraProjectionHistoryLabel, cpChange, cpTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(cpTx)) == MMS_OK &&
              f.app->state.cameraPerspective == 1 &&
              f.history.UndoCount() == cpUndoBefore + 1,
              "is_orthographic commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->state.cameraPerspective == 0 &&
              f.history.UndoCount() == cpUndoBefore && f.history.RedoCount() == 1,
              "is_orthographic undo restores previous value");
        Check(f.history.History(true) == MMS_OK &&
              f.app->state.cameraPerspective == 1 &&
              f.history.UndoCount() == cpUndoBefore + 1 && !f.history.RedoCount(),
              "is_orthographic redo reapplies new value");

        f.Refresh();
        float decodedFov = 0.0f;
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float target = 45.0f;
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraFov), &target, sizeof(target));
            f.Capture();
            Check(DecodeLegacyCameraFovWriteback(*f.edits, decodedFov) == MMS_OK && decodedFov == 45.0f,
                  "fov writeback decodes valid finite float");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float nanVal = std::numeric_limits<float>::quiet_NaN();
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraFov), &nanVal, sizeof(nanVal));
            f.Capture();
            Check(DecodeLegacyCameraFovWriteback(*f.edits, decodedFov) == MMS_E_ARGUMENT,
                  "fov writeback rejects NaN");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float target = 45.0f;
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraFov), &target, sizeof(target));
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyCameraFovWriteback(*f.edits, decodedFov) == MMS_E_UNSUPPORTED,
                  "fov writeback rejects mixed edit");
        }
        std::shared_ptr<HistoryChange> cfChange;
        const auto cfUndoBefore = f.history.UndoCount();
        Check(PlanCameraFov(*f.app, 30.0f, cfChange) == MMS_OK && cfChange == nullptr,
              "PlanCameraFov is no-op for unchanged value");
        Check(PlanCameraFov(*f.app, 45.0f, cfChange) == MMS_OK && cfChange != nullptr,
              "PlanCameraFov produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> cfTx;
        Check(f.history.PrepareNative(kCameraFovHistoryLabel, cfChange, cfTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(cfTx)) == MMS_OK &&
              f.app->state.cameraFov == 45.0f &&
              f.history.UndoCount() == cfUndoBefore + 1,
              "fov commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->state.cameraFov == 30.0f &&
              f.history.UndoCount() == cfUndoBefore && f.history.RedoCount() == 1,
              "fov undo restores previous value");
        Check(f.history.History(true) == MMS_OK &&
              f.app->state.cameraFov == 45.0f &&
              f.history.UndoCount() == cfUndoBefore + 1 && !f.history.RedoCount(),
              "fov redo reapplies new value");

        f.app->state.cameraPerspective = origPersp;
        f.app->state.cameraFov = origFov;
    }

    // Batch-2 authored light_direction (MMDAppState::lightDirection[3]) via PlanLightDirection.
    {
        f.app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
        struct LightPoolGuard {
            MMDApp* app;
            SharedHistory* history;
            ~LightPoolGuard() {
                history->Reset();
                mdl::KeyPoolDestroy(app->LightKeys());
                app->LightKeys() = nullptr;
            }
        } lightGuard{f.app.get(), &f.history};
        const std::array<float, 3> origDir = {
            f.app->LightDirection()[0], f.app->LightDirection()[1], f.app->LightDirection()[2]
        };
        const std::array<float, 3> origColor = {
            f.app->LightColor()[0], f.app->LightColor()[1], f.app->LightColor()[2]
        };
        f.app->LightColor()[0] = 0.6f; f.app->LightColor()[1] = 0.6f; f.app->LightColor()[2] = 0.6f;
        f.app->LightDirection()[0] = -0.5f; f.app->LightDirection()[1] = -1.0f; f.app->LightDirection()[2] = 0.5f;

        std::array<float, 3> decodedDir{};
        unsigned decodedMask = 0;
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float nx = 0.25f;
            std::memcpy(rawRoot + offsetof(MMDAppState, lightDirection), &nx, sizeof(nx));
            f.Capture();
            Check(DecodeLegacyLightDirectionWriteback(*f.edits, decodedDir, decodedMask) == MMS_OK &&
                  decodedMask == 0x1u && decodedDir[0] == 0.25f,
                  "light_direction writeback decodes single-axis edit");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float vec[3] = {0.25f, -0.75f, 0.5f};
            std::memcpy(rawRoot + offsetof(MMDAppState, lightDirection), vec, sizeof(vec));
            f.Capture();
            Check(DecodeLegacyLightDirectionWriteback(*f.edits, decodedDir, decodedMask) == MMS_OK &&
                  decodedMask == 0x3u && decodedDir[0] == 0.25f && decodedDir[1] == -0.75f,
                  "light_direction writeback decodes multi-axis edit mask");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float nanVal = std::numeric_limits<float>::quiet_NaN();
            std::memcpy(rawRoot + offsetof(MMDAppState, lightDirection) + sizeof(float), &nanVal, sizeof(nanVal));
            f.Capture();
            Check(DecodeLegacyLightDirectionWriteback(*f.edits, decodedDir, decodedMask) == MMS_E_ARGUMENT,
                  "light_direction writeback rejects NaN");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float nx = 0.25f;
            std::memcpy(rawRoot + offsetof(MMDAppState, lightDirection), &nx, sizeof(nx));
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyLightDirectionWriteback(*f.edits, decodedDir, decodedMask) == MMS_E_UNSUPPORTED,
                  "light_direction writeback rejects mixed edit");
        }
        std::shared_ptr<HistoryChange> ldChange;
        const auto ldUndoBefore = f.history.UndoCount();
        Check(PlanLightDirection(*f.app, {-0.5f, -1.0f, 0.5f}, 0x7u, ldChange) == MMS_OK && ldChange == nullptr,
              "PlanLightDirection is no-op for unchanged direction");
        Check(PlanLightDirection(*f.app, {0.25f, -0.75f, 0.5f}, 0x3u, ldChange) == MMS_OK && ldChange != nullptr,
              "PlanLightDirection produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> ldTx;
        Check(f.history.PrepareNative(kLightPoseFieldHistoryLabel, ldChange, ldTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(ldTx)) == MMS_OK &&
              f.app->LightDirection()[0] == 0.25f &&
              f.app->LightDirection()[1] == -0.75f &&
              f.history.UndoCount() == ldUndoBefore + 1,
              "light_direction commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->LightDirection()[0] == -0.5f &&
              f.app->LightDirection()[1] == -1.0f &&
              f.history.UndoCount() == ldUndoBefore && f.history.RedoCount() == 1,
              "light_direction undo restores previous direction");
        Check(f.history.History(true) == MMS_OK &&
              f.app->LightDirection()[0] == 0.25f &&
              f.app->LightDirection()[1] == -0.75f &&
              f.history.UndoCount() == ldUndoBefore + 1 && !f.history.RedoCount(),
              "light_direction redo reapplies new direction");
        for (unsigned k = 0; k < 3u; ++k) {
            f.app->LightDirection()[k] = origDir[k];
            f.app->LightColor()[k] = origColor[k];
        }
    }

    // Batch-2 authored camera pose (camera_pos/rot/distance) via PlanCameraPose reusing CameraPoseChange.
    {
        const std::array<float, 7> origPose = {
            f.app->CameraPositionX(), f.app->CameraPositionY(), f.app->CameraPositionZ(),
            f.app->CameraPitch(), f.app->CameraYaw(), f.app->CameraRoll(), f.app->CameraDistance()
        };
        f.app->CameraPositionX() = 0.0f;
        f.app->CameraPositionY() = 10.0f;
        f.app->CameraPositionZ() = 0.0f;
        f.app->CameraPitch() = 0.0f;
        f.app->CameraYaw() = 0.0f;
        f.app->CameraRoll() = 0.0f;
        f.app->CameraDistance() = -45.0f;

        std::array<float, 7> decodedPose{};
        unsigned decodedMask = 0;
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float px = 1.5f;
            const float dist = -60.0f;
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraPosX), &px, sizeof(px));
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraDistance), &dist, sizeof(dist));
            f.Capture();
            Check(DecodeLegacyCameraPoseWriteback(*f.edits, decodedPose, decodedMask) == MMS_OK &&
                  decodedMask == ((1u << 0) | (1u << 6)) &&
                  decodedPose[0] == 1.5f && decodedPose[6] == -60.0f,
                  "camera pose writeback decodes pos.x and distance");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float nanVal = std::numeric_limits<float>::quiet_NaN();
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraYaw), &nanVal, sizeof(nanVal));
            f.Capture();
            Check(DecodeLegacyCameraPoseWriteback(*f.edits, decodedPose, decodedMask) == MMS_E_ARGUMENT,
                  "camera pose writeback rejects NaN");
        }
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            const float py = 12.0f;
            std::memcpy(rawRoot + offsetof(MMDAppState, cameraPosY), &py, sizeof(py));
            rawRoot[offsetof(MMDAppState, slotIdx)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyCameraPoseWriteback(*f.edits, decodedPose, decodedMask) == MMS_E_UNSUPPORTED,
                  "camera pose writeback rejects mixed edit");
        }
#if defined(_M_X64)
        f.Refresh();
        {
            auto* rawRoot = static_cast<unsigned char*>(f.view->Root());
            rawRoot[offsetof(MMDAppState, pad38)] ^= 0x1;
            f.Capture();
            Check(DecodeLegacyCameraPoseWriteback(*f.edits, decodedPose, decodedMask) == MMS_E_UNSUPPORTED,
                  "camera pose writeback rejects x64 pad38 byte edit");
        }
#endif
        std::shared_ptr<HistoryChange> cpChange;
        const auto cpUndoBefore = f.history.UndoCount();
        Check(PlanCameraPose(*f.app, {0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 0.0f, -45.0f}, 0x7Fu, cpChange) == MMS_OK &&
              cpChange == nullptr,
              "PlanCameraPose is no-op for unchanged pose");
        const std::array<float, 7> nextPose = {1.5f, 10.0f, 0.0f, 0.0f, 0.25f, 0.0f, -60.0f};
        const unsigned nextMask = (1u << 0) | (1u << 4) | (1u << 6);
        Check(PlanCameraPose(*f.app, nextPose, nextMask, cpChange) == MMS_OK && cpChange != nullptr,
              "PlanCameraPose produces a history change");
        std::unique_ptr<SharedHistory::NativeTransaction> cpTx;
        Check(f.history.PrepareNative(kCameraPoseFieldHistoryLabel, cpChange, cpTx,
                  SharedHistory::NativeIntent::ExplicitCommit) == MMS_OK &&
              f.history.CommitNative(std::move(cpTx)) == MMS_OK &&
              f.app->CameraPositionX() == 1.5f &&
              f.app->CameraYaw() == 0.25f &&
              f.app->CameraDistance() == -60.0f &&
              f.history.UndoCount() == cpUndoBefore + 1,
              "camera pose commits through SharedHistory");
        Check(f.history.History(false) == MMS_OK &&
              f.app->CameraPositionX() == 0.0f &&
              f.app->CameraYaw() == 0.0f &&
              f.app->CameraDistance() == -45.0f &&
              f.history.UndoCount() == cpUndoBefore && f.history.RedoCount() == 1,
              "camera pose undo restores previous pose");
        Check(f.history.History(true) == MMS_OK &&
              f.app->CameraPositionX() == 1.5f &&
              f.app->CameraYaw() == 0.25f &&
              f.app->CameraDistance() == -60.0f &&
              f.history.UndoCount() == cpUndoBefore + 1 && !f.history.RedoCount(),
              "camera pose redo reapplies new pose");

        f.app->CameraPositionX() = origPose[0];
        f.app->CameraPositionY() = origPose[1];
        f.app->CameraPositionZ() = origPose[2];
        f.app->CameraPitch() = origPose[3];
        f.app->CameraYaw() = origPose[4];
        f.app->CameraRoll() = origPose[5];
        f.app->CameraDistance() = origPose[6];
    }

    std::cout << "PASS Batch-1 MMDMainData nav controlled write-back (no SharedHistory pollution)\n";
}

int wmain(int argc, wchar_t** argv) {
    try { RoundTrip(); Rejection(); RejectPreviewPoolWrites(); EmptyAndBudget(); RecordingAndGates(); ParentAndPool();
        Check(argc == 3, "optimized and unoptimized reference DLL paths required");
        BoneRoundTrip(); BoneRejection(); BoneFlagOverlap(); ProjectedBoneEdits(); BoneBudgetAndReplay(); BoneOwnershipAndPolicy();
        AppendBoneKeysTogether();
        BoneKeyPayloadOwnership();
        LiveBoneKeyPhysics();
        MorphHistory(); MorphRejection();
        LightHistory(); LightRejection();
        GlobalKeyPoolHistory();
        AccessoryKeyPoolHistory();
        AccessoryRecordHistory();
        EnvScalarHistory();
        ModelRecordHistory();
        ViewToggleHistory();
        SessionParamHistory();
        WorkspaceParamHistory();
        EditorStateHistory();
        PathBlockHistory();
        WindowUiStateHistory();
        MaterialRecordHistory();
        PhysicsRecordHistory();
        RootArrayMirrorHistory();
        RuntimeMiscHistory();
        RootMirror2History();
        KeyStateHistory();
        UiLatchHistory();
        DisjointRebaseAndArbiterChecks();
        NavWritebackChecks();
        Batch2ScalarSessionEndChecks();
        NegativeBoundDragChecks();
        ReferenceDll(argv[1]); ReferenceDll(argv[2]); ReferenceBoneDll(argv[1]); ReferenceBoneDll(argv[2]);
        SessionDll(argv[1], argv[2]); SessionCancellation(); SessionFailureRecovery(); SessionMeshes(argv[1]); SessionMeshes(argv[2]);
        SessionKeyboardInput();
        std::cout << "PASS legacy camera and multi-model bone history: real reference projection, atomic prepare/publish, undo/redo, whole-edit rejection and stale ownership\n";
        return 0;
    } catch (const std::exception& e) { failAfter = -1; std::cerr << e.what() << '\n'; return 1; }
}
