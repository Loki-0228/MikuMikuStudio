#include "native_pose_axis.hpp"
#include "mikumikustudio/bone_euler_order.hpp"
#include "mikumikustudio/rotation_edit.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "native_global_commands.hpp"
#include "native_pose_scope.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/bone_edit_axes.hpp"
#include "mikumikustudio/background_save.hpp"
#include "mikumikustudio/bone_rotation_readout.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/native_edit_history.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/ui_control_readout.hpp"
#include "mikumikustudio/undo_storage.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>

namespace mikumikustudio::plugins {
namespace {
bool PoseMenuReady(MMDApp& app) noexcept {
    return !app.PlaybackActive() && !app.FrameStepPlayback() &&
        !app.state.recordPlaybackStartPending && !app.SceneMutationInProgress() &&
        !bake::UiLocked() && !SceneSaveBlocksEdits() && !GetCapture() &&
        !app.FrameRangeDialog() && !app.state.frameCopyDialog && !app.RecordingWindow() &&
        !app.GravitySettingDialog() && !app.GroundShadowColorDialog() && !app.AccessoryOrderArray() &&
        !app.state.accessoryEditDialogOpen && !NativeModelOutlineDialogBlocks(app) &&
        !app.CameraMode() && app.SelectedModelSlot() < kModelSlotCount;
}
void ReplacePositionDraft(MMDApp& app, int axis) noexcept {
    if (axis < 0 || axis > 2) return;
    float value = 0;
    if (app.CameraMode()) value = app.CameraPositionAxis(axis);
    else {
        auto* model = app.SelectedModel(); const auto* record = mdl::Mdl(model);
        if (!record || !record->boneTable || record->selectedBone < 0 ||
            unsigned(record->selectedBone) >= record->boneCount) return;
        const auto& bone = record->boneTable[record->selectedBone];
        // Same null-safe edited check as PostViewRefresh: a nonzero
        // bonePhysicsState byte shows the live trans, not the physics backup.
        const auto* edited = record->bonePhysicsState;
        const float* display = (edited == nullptr || edited[record->selectedBone] == 0) &&
            app.PlaybackPhysicsMode() == 3 && bone.hasRigidBody ? bone.ikBackup : bone.trans;
        value = display[axis];
    }
    if (!std::isfinite(value)) return;
    const HWND owner = app.FloatingWindow() ? app.FloatingWindow() : app.MainWindow();
    const HWND edit = GetDlgItem(owner, panel::kReadoutPosXEdit + axis);
    char text[64]{}; sprintf_s(text, sizeof text, "%1.2f", double(value));
    // This is a successful explicit discard, including a data no-op. Avoid a
    // full pose refresh: nonidentity scale may still have private transforms,
    // and unrelated coordinate drafts must remain untouched. Discard the bit
    // even if a later optional text write fails; a normal readout refresh can
    // retry its caption, and focus loss must not revive the discarded draft.
    SendMessageA(edit, EM_SETMODIFY, FALSE, 0);
    ui::SetReadoutTextIfChangedA(edit, text);
}
// A readout publication outlives the pose transaction, but not the captured
// object/window identities. Every native text message can invoke a subclass.
struct RotationLegacyRing {
    std::array<mdl::UndoRing, 2> rings{};
    std::array<std::uint32_t, 2> cursors{};
    unsigned char undoDirty = 0, redoDirty = 0;
    std::uint64_t scaleRevision = 0;
    void Capture(const unsigned char* model) noexcept {
        const auto& record = *mdl::Mdl(model);
        std::memcpy(rings.data(), record.undoRings, sizeof(rings));
        std::memcpy(cursors.data(), record.undoState, sizeof(cursors));
        undoDirty = record.undoDirty; redoDirty = record.redoDirty;
        scaleRevision = bone_scale::Revision(model);
    }
    bool Current(const unsigned char* model) const noexcept {
        const auto& record = *mdl::Mdl(model);
        return !std::memcmp(rings.data(), record.undoRings, sizeof(rings)) &&
            !std::memcmp(cursors.data(), record.undoState, sizeof(cursors)) &&
            undoDirty == record.undoDirty && redoDirty == record.redoDirty &&
            scaleRevision == bone_scale::Revision(model);
    }
};
struct RotationResetReadout {
    SharedHistory* history = nullptr;
    RotationLegacyRing legacyRing;
    std::uint64_t scene = 0;
    HWND main = nullptr, undo = nullptr, redo = nullptr;
    int physicsMode = 0;
    unsigned char physicsDisabled = 0;
    bool rigid = false;
    std::array<float, 3> position{};
    std::array<float, 3> angleState{};
    unsigned char* selection = nullptr;
    unsigned char selected = 0;
    std::uint64_t binding = 0, revision = 0;
    MmsObjectRef object{};
    unsigned slot = 0, count = 0, draftMask = 0, cacheMask = 0;
    int bone = -1, frame = 0;
    unsigned char* model = nullptr;
    mdl::BoneRecord* bones = nullptr;
    unsigned char* flags = nullptr;
    unsigned char dirty = 0;
    HWND owner = nullptr;
    std::array<HWND, 4> edits{};
    std::array<float, 4> rotation{};
    std::array<float, 3> degrees{};

    MmsResult Prepare(MMDApp& app, SharedHistory* journal, unsigned mask) {
        history = journal; binding = BoundNativePoseGeneration(&app); scene = app.SceneGeneration();
        if (journal) if (const auto result = journal->Revision(revision)) return result;
        slot = app.SelectedModelSlot(); frame = app.CurrentFrame();
        model = app.SelectedModel(); object = SceneObjectIdentity(model);
        const auto& record = *mdl::Mdl(model);
        bone = record.selectedBone; count = record.boneCount;
        bones = record.boneTable; flags = record.bonePhysicsState;
        dirty = flags[bone];
        std::memcpy(rotation.data(), bones[bone].rotQuat, sizeof(rotation));
        if (!journal) {
            legacyRing.Capture(model); scene = app.SceneGeneration();
            main = app.MainWindow();
            undo = GetDlgItem(main, panel::kUndoButton); redo = GetDlgItem(main, panel::kRedoButton);
            physicsMode = app.PlaybackPhysicsMode(); rigid = bones[bone].hasRigidBody != 0;
            physicsDisabled = bones[bone].physicsDisabled;
            std::memcpy(position.data(), bones[bone].trans, sizeof(position));
            selection = record.boneSelection; selected = selection ? selection[bone] : 0;
            angleState = {app.BoneRotationEditDegreesX(), app.BoneRotationEditDegreesY(), app.BoneRotationEditDegreesZ()};
        }
        owner = app.FloatingWindow() ? app.FloatingWindow() : app.MainWindow();
        for (int axis = 0; axis < int(edits.size()); ++axis)
            edits[axis] = GetDlgItem(owner, panel::kReadoutRotXEdit + axis);
        draftMask = mask;
        return MMS_OK;
    }
    MmsResult Prepare(MMDApp& app, SharedHistory& journal, unsigned mask) {
        return Prepare(app, &journal, mask);
    }
    bool Current(MMDApp& app, bool comparePose = true, bool compareRevision = true) const noexcept {
        // Membership and binding checks precede all saved-pointer reads.
        if (!model || BoneCommandHistory(&app) != history || app.SceneGeneration() != scene ||
            BoundNativePoseGeneration(&app) != binding || app.CameraMode() ||
            app.SelectedModelSlot() != slot || app.CurrentFrame() != frame ||
            app.ModelSlot(slot) != model || !SceneObjectPresent(model, object.id)) return false;
        MmsObjectRef live{};
        if (!FindSceneObjectIdentity(model, live) || live.generation != object.generation) return false;
        std::uint64_t now = 0;
        if (history) {
            if (history->Revision(now) != MMS_OK || (compareRevision && now != revision) ||
                history->CheckNativeNavigation() != MMS_OK) return false;
        } else if (app.SceneGeneration() != scene || app.MainWindow() != main ||
            (main && !IsWindow(main)) || GetDlgItem(main, panel::kUndoButton) != undo ||
            GetDlgItem(main, panel::kRedoButton) != redo ||
            (undo && (!IsWindow(undo) || GetParent(undo) != main)) ||
            (redo && (!IsWindow(redo) || GetParent(redo) != main)) ||
            (compareRevision && !legacyRing.Current(model))) return false;
        const auto& record = *mdl::Mdl(model);
        if (record.boneTable != bones || record.bonePhysicsState != flags ||
            record.boneCount != count || record.selectedBone != bone) return false;
        if (comparePose && (flags[bone] != dirty ||
            std::memcmp(bones[bone].rotQuat, rotation.data(), sizeof(rotation)))) return false;
        if (!history && (app.PlaybackPhysicsMode() != physicsMode ||
            (bones[bone].hasRigidBody != 0) != rigid || bones[bone].physicsDisabled != physicsDisabled ||
            record.boneSelection != selection || (selection && selection[bone] != selected) ||
            std::memcmp(bones[bone].trans, position.data(), sizeof(position)))) return false;
        if (!history) {
            const std::array<float, 3> currentAngles{app.BoneRotationEditDegreesX(),
                app.BoneRotationEditDegreesY(), app.BoneRotationEditDegreesZ()};
            if (std::memcmp(currentAngles.data(), angleState.data(), sizeof(angleState))) return false;
        }
        if ((app.FloatingWindow() ? app.FloatingWindow() : app.MainWindow()) != owner ||
            (owner && !IsWindow(owner))) return false;
        for (int axis = 0; axis < int(edits.size()); ++axis) if (draftMask & (1u << axis)) {
            if (GetDlgItem(owner, panel::kReadoutRotXEdit + axis) != edits[axis] ||
                (edits[axis] && (!IsWindow(edits[axis]) || GetParent(edits[axis]) != owner))) return false;
        }
        return true;
    }
    bool Seal(MMDApp& app) noexcept {
        // No UI is dispatched between Commit and this capture. A later
        // publication may change the journal, object, selection or windows.
        if (!Current(app, false, false)) return false;
        if (history) {
            if (history->Revision(revision) != MMS_OK) return false;
        } else legacyRing.Capture(model);
        dirty = flags[bone];
        std::memcpy(rotation.data(), bones[bone].rotQuat, sizeof(rotation));
        return Current(app);
    }
    void PublishLegacy(MMDApp& app) const noexcept {
        if (history || !Current(app)) return;
        app.SceneModified() = app.RecordedFrameCountByte1() = 1;
        try { updates::RequestViewport(&app, false); } catch (...) {}
        if (!Current(app)) return;
        if (undo) EnableWindow(undo, TRUE);
        if (!Current(app)) return;
        if (redo) EnableWindow(redo, FALSE);
    }
    void Replace(MMDApp& app) noexcept {
        if (!Current(app)) return;
        if (cacheMask & 1u) app.BoneRotationEditDegreesX() = degrees[0];
        if (cacheMask & 2u) app.BoneRotationEditDegreesY() = degrees[1];
        if (cacheMask & 4u) app.BoneRotationEditDegreesZ() = degrees[2];
        if (!history) angleState = {app.BoneRotationEditDegreesX(),
            app.BoneRotationEditDegreesY(), app.BoneRotationEditDegreesZ()};
        const bool quaternion = rotation_edit::QuaternionInput();
        for (int axis = 0; axis < (quaternion ? 4 : 3); ++axis) {
            if (!(draftMask & (1u << axis)) || !edits[axis]) continue;
            if (!Current(app)) return;
            const HWND edit = edits[axis];
            SendMessageA(edit, EM_SETMODIFY, FALSE, 0);
            if (!Current(app)) return;
            float value = quaternion ? rotation[axis] : degrees[axis];
            if (!quaternion && std::fabs(static_cast<double>(value)) < 1e-7f) value = 0.0f;
            char text[64]{};
            sprintf_s(text, sizeof text, quaternion ? "%.9g" : "%1.1f", double(value));
            // Keep equal-text repaint suppression, with identity checks
            // between the individual messages used by the generic helper.
            const int length = GetWindowTextLengthA(edit);
            if (!Current(app)) return;
            bool matches = false;
            if (length == static_cast<int>(std::strlen(text))) {
                char previous[64]{};
                const int read = GetWindowTextA(edit, previous, sizeof previous);
                if (!Current(app)) return;
                matches = read == length && std::strcmp(previous, text) == 0;
            }
            if (!matches) {
                SetWindowTextA(edit, text);
                if (!Current(app)) return;
            }
        }
    }
};
MmsResult RotationTarget(MMDApp& app, int axis, NativePoseAxisSource source,
                         float target[4]) {
    const float degrees[3] = {app.BoneRotationEditDegreesX(),
        app.BoneRotationEditDegreesY(), app.BoneRotationEditDegreesZ()};
    const auto* model = app.SelectedModel();
    const auto order = bone_euler::Get(model, mdl::Mdl(model)->selectedBone);
    if (order != bone_euler::kDefault) {
        std::array<float, 3> angles{degrees[0], degrees[1], degrees[2]};
        angles[axis] = 0.f;
        return bone_euler::Compose(order, angles, target) ? MMS_OK : MMS_E_ARGUMENT;
    }
    float x = 0, y = 0, z = 0;
    if (source == NativePoseAxisSource::FloatingWindow) {
        // Preserve the separate window's float intermediates and constants.
        constexpr float low = 3.141592025756836f, high = 3.141594886779785f;
        if (axis != 0) x = degrees[0] * high / 180.0f;
        if (axis != 1) y = -degrees[1] * low / 180.0f;
        if (axis != 2) z = -degrees[2] * low / 180.0f;
    } else {
        constexpr double pi = 3.1415926535897931, piFloat = 3.1415927410125732;
        if (axis != 0) x = static_cast<float>(double(degrees[0]) * piFloat / 180.0);
        if (axis != 1) y = static_cast<float>(-double(degrees[1]) * pi / 180.0);
        if (axis != 2) z = static_cast<float>(-double(degrees[2]) * pi / 180.0);
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return MMS_E_ARGUMENT;
    auto& math = d3dx::Get();
    if (!math.Load() || !math.rotX || !math.rotY || !math.rotZ ||
        !math.multiply || !math.quatFromMatrix) return MMS_E_NOT_READY;
    if (source == NativePoseAxisSource::FloatingWindow) {
        d3dx::D3DXMATRIXF rz{}, rx{}, ry{}, rotation{};
        math.rotZ(&rz, z); math.rotX(&rx, x);
        math.multiply(&rotation, &rz, &rx);
        math.rotY(&ry, y); math.multiply(&rotation, &rotation, &ry);
        math.quatFromMatrix(target, &rotation);
    } else {
        d3dx::D3DXMATRIXF rotation{}, axisRotation{};
        math.rotZ(&rotation, z); math.rotX(&axisRotation, x);
        math.multiply(&rotation, &rotation, &axisRotation);
        math.rotY(&axisRotation, y);
        math.multiply(&rotation, &rotation, &axisRotation);
        math.quatFromMatrix(target, &rotation);
    }
    for (int i = 0; i < 4; ++i)
        if (!std::isfinite(target[i])) return MMS_E_ARGUMENT;
    return MMS_OK;
}

MmsResult ScaleTarget(MMDApp& app, unsigned char* model, int bone, int axis,
                      bone_scale::Matrix& target, float desired = 1.0f) {
    // Resolve view-axis D3DX calls and the scale readout before capture.
    float values[3]{};
    if (!BoneScaleReadoutAt(&app, bone, values) ||
        !std::isfinite(values[axis]) || values[axis] <= 1.0e-8f)
        return MMS_E_ARGUMENT;
    const auto scale = bone_scale::Pose(model, bone);
    target = scale;
    if (std::fabs(values[axis] - desired) < 1.0e-6f) return MMS_OK;
    bone_scale::ApplyTransforms(model);
    const auto current = bone_scale::Linear(mdl::Bones(model)[bone].matInit);
    bone_scale::Matrix inverseScale, inverseBasis;
    if (!bone_scale::Inverse(scale, inverseScale)) return MMS_E_ARGUMENT;
    const auto basis = bone_scale::Multiply(inverseScale, current);
    if (!bone_scale::Valid(basis) || !bone_scale::Inverse(basis, inverseBasis))
        return MMS_E_ARGUMENT;
    float direction[3]{};
    const int mode = EffectiveCoordinateState(&app);
    if (mode == 2) ViewWorldAxis(&app, axis, direction);
    else if (mode == 1) direction[axis] = 1.0f;
    else {
        float local[16]{};
        BoneLocalAxesForBone(model, bone, local);
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k)
                direction[c] += local[axis * 4 + k] * current.v[k * 3 + c];
    }
    // Same axis-conjugation and float rounding as SetSelectedBoneScaleAxis /
    // bone_scale::Scale, with SetPose deferred until the scope has captured it.
    double lengthSquared = 0;
    for (float value : direction) lengthSquared += double(value) * value;
    const float factor = desired / values[axis];
    if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-20 ||
        !std::isfinite(factor) || factor <= 0) return MMS_E_ARGUMENT;
    bone_scale::Matrix delta;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            delta.v[i * 3 + j] += float((factor - 1) * double(direction[i]) *
                direction[j] / lengthSquared);
    delta = bone_scale::Multiply(bone_scale::Multiply(basis, delta), inverseBasis);
    target = bone_scale::Multiply(scale, delta);
    return bone_scale::Valid(target) ? MMS_OK : MMS_E_ARGUMENT;
}
// A mode-3 rigid bone with a clear physics marker still shows the physics
// backup. An explicit reset takes such a bone over inside the pose
// transaction even when the authored value already equals the target: the
// dirty 0 -> 1 change is the edit, so undo restores the physical readout.
// Callers have already validated the bone table, marker table and index.
// The editor's explicit position reset authors the frame even at zero.
// A numeric assignment and a detached value-only transaction keep their
// no-op semantics. Rigid bodies use the separate takeover rule below.
bool MarkPositionReset(MMDApp& app, SharedHistory* history, const mdl::ModelRecord& model,
                       unsigned bone) noexcept {
    return history && !model.bonePhysicsState[bone] && !model.boneTable[bone].hasRigidBody &&
        history == NativeHistory(&app);
}
bool PhysicsResetTakeover(MMDApp& app, const mdl::ModelRecord& native,
                          int bone) noexcept {
    return app.PlaybackPhysicsMode() == 3 && native.boneTable[bone].hasRigidBody != 0 &&
        native.bonePhysicsState[bone] == 0;
}

MmsResult ResetAxis(MMDApp& app, SharedHistory& history, NativePoseAxisKind kind,
                   int axis, NativePoseAxisSource source, bool& changed,
                   RotationResetReadout& readout, NativePoseScope& scope) {
    changed = false;
    if (axis < 0 || axis > 2) return MMS_E_ARGUMENT;
    if (!PoseMenuReady(app)) return MMS_E_NOT_READY;
    // Scale readout preparation can rebuild derived caches. Refuse a reserved
    // journal before doing that work, as well as before authoring the pose.
    if (const auto result = history.CheckNativeNavigation()) return result;
    if (const auto result = history.CheckNativeEdit()) return result;
    auto* model = app.SelectedModel();
    auto* record = mdl::Mdl(model);
    if (!record || !record->boneTable || !record->bonePhysicsState ||
        record->selectedBone < 0 ||
        static_cast<unsigned>(record->selectedBone) >= record->boneCount)
        return MMS_E_NOT_READY;
    const int bone = record->selectedBone;
    auto& pose = record->boneTable[bone];
    const bool takeover = PhysicsResetTakeover(app, *record, bone);
    float quaternion[4]{};
    bone_scale::Matrix scale;
    if (kind == NativePoseAxisKind::Position) {
        if (!takeover && pose.trans[axis] == 0.0f && !MarkPositionReset(app,&history,*record,bone)) return MMS_OK;
    } else if (kind == NativePoseAxisKind::Rotation) {
        if (const auto result = readout.Prepare(app, history, 1u << axis)) return result;
        const float degrees[3] = {app.BoneRotationEditDegreesX(),
            app.BoneRotationEditDegreesY(), app.BoneRotationEditDegreesZ()};
        // Resetting an already zero readout must not round-trip the other
        // Euler axes and discard redo merely through conversion rounding. A
        // takeover still needs the target quaternion from RotationTarget.
        if (!takeover && degrees[axis] == 0.0f) {
            readout.degrees[axis] = 0.0f;
            readout.cacheMask = 1u << axis;
            return MMS_OK;
        }
        if (const auto result = RotationTarget(app, axis, source, quaternion)) return result;
        auto& math = d3dx::Get();
        if (!math.matrixRotationQuaternion) return MMS_E_NOT_READY;
        d3dx::D3DXMATRIXF matrix{}; math.matrixRotationQuaternion(&matrix, quaternion);
        for (const auto& row : matrix.m) for (float value : row)
            if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        const auto order = bone_euler::Get(model, bone);
        readout.degrees = order == bone_euler::kDefault
            ? ui::BoneRotationDegreesFromMatrix(matrix) : bone_euler::Degrees(matrix, order);
        for (float value : readout.degrees) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        readout.cacheMask = 7u;
        if (!readout.Current(app)) return MMS_E_STALE;
        if (!takeover && !std::memcmp(pose.rotQuat, quaternion, sizeof(quaternion))) return MMS_OK;
    } else if (kind == NativePoseAxisKind::Scale) {
        if (!bone_scale::Enabled(&app)) return MMS_E_NOT_READY;
        if (const auto result = ScaleTarget(app, model, bone, axis, scale)) return result;
        if (scale == bone_scale::Pose(model, bone)) return MMS_OK;
    } else return MMS_E_ARGUMENT;

    const char* label = kind == NativePoseAxisKind::Position ? "Reset bone position axis" :
        kind == NativePoseAxisKind::Rotation ? "Reset bone rotation axis" : "Reset bone scale axis";
    if (const auto result = scope.BeginBoneCommand(app, history, label)) return result;
    if (kind == NativePoseAxisKind::Position) pose.trans[axis] = 0.0f;
    else if (kind == NativePoseAxisKind::Rotation)
        std::memcpy(pose.rotQuat, quaternion, sizeof(quaternion));
    else if (!bone_scale::SetPose(model, bone, scale)) return MMS_E_ARGUMENT;
    record->bonePhysicsState[bone] = 1;
    return scope.Commit(changed);
}
bool RotationSlotOwnsBuffers(const mdl::ModelRecord& record, unsigned next) noexcept {
    const auto& target = record.undoRings[0].slots[next];
    if (target.bonePose && target.bonePose == target.auxiliaryPose) return false;
    for (unsigned ring = 0; ring < 2; ++ring) for (unsigned slot = 0; slot < 30; ++slot) {
        if (!ring && slot == next) continue;
        const auto& other = record.undoRings[ring].slots[slot];
        for (const void* owned : {static_cast<const void*>(target.bonePose),
                                 static_cast<const void*>(target.auxiliaryPose)})
            if (owned && (owned == other.bonePose || owned == other.auxiliaryPose)) return false;
    }
    return true;
}

MmsResult CaptureLegacyPoseUndo(MMDApp& app, unsigned char* model, const int* indices, std::size_t count) {
    auto& record = *mdl::Mdl(model);
    if (record.undoState[0] >= 30 || record.undoState[1] >= 30) return MMS_E_NOT_READY;
    const unsigned next = (record.undoState[0] + 1) % 30;
    if (!RotationSlotOwnsBuffers(record, next)) return MMS_E_NOT_READY;
    const auto release = [](mdl::BonePoseSnapshot* value) { undo_storage::Free(value); };
    std::unique_ptr<mdl::BonePoseSnapshot, decltype(release)> snapshot(
        static_cast<mdl::BonePoseSnapshot*>(undo_storage::Allocate(sizeof(mdl::BonePoseSnapshot) * count)), release);
    std::memset(snapshot.get(), 0, sizeof(mdl::BonePoseSnapshot) * count);
    for (std::size_t i = 0; i < count; ++i) {
        const int bone = indices[i];
        auto& saved = snapshot.get()[i];
        saved.boneIndex = bone;
        std::memcpy(saved.position, record.boneTable[bone].trans, sizeof(saved.position));
        std::memcpy(saved.rotation, record.boneTable[bone].rotQuat, sizeof(saved.rotation));
        saved.physicsDisabled = record.bonePhysicsState[bone];
    }
    auto sides = bone_scale::PrepareUndoCapture(model, next);
    if (!sides->IsCurrent()) return MMS_E_STALE;
    sides->Publish();
    auto& undo = record.undoRings[0].slots[next];
    undo_storage::Free(undo.bonePose);
    undo_storage::Free(undo.auxiliaryPose);
    undo = {};
    undo.operation = 1;
    undo.dirty = static_cast<int>(count);
    undo.frame = unsigned(app.CurrentFrame());
    undo.bonePose = snapshot.release();
    record.undoState[0] = record.undoState[1] = next;
    record.undoDirty = 1;
    record.redoDirty = 0;
    legacy_undo::MarkPublished(record);
    return MMS_OK;
}
// A negative axis denotes the whole-rotation menu command. The ordinary
// runtime keeps the native ring; no temporary common-history binding is made.
MmsResult ResetUnboundRotation(MMDApp& app, int axis, NativePoseAxisSource source, const float* explicitRotation = nullptr) {
    if (axis < -1 || axis > 2) return MMS_E_ARGUMENT;
    if (BoundNativePoseHistory(&app) || !PoseMenuReady(app)) return MMS_E_NOT_READY;
    auto* model = app.SelectedModel(); auto* record = mdl::Mdl(model);
    if (!record || !record->boneTable || !record->bonePhysicsState ||
        record->selectedBone < 0 || unsigned(record->selectedBone) >= record->boneCount ||
        record->undoState[0] >= 30 || record->undoState[1] >= 30) return MMS_E_NOT_READY;
    const int bone = record->selectedBone;
    const bool whole = axis == -1, takeover = PhysicsResetTakeover(app, *record, bone);
    RotationResetReadout readout;
    if (const auto result = readout.Prepare(app, nullptr, explicitRotation ? 0u : whole ? (rotation_edit::QuaternionInput() ? 15u : 7u) : (1u << axis))) return result;
    float quaternion[4]{0, 0, 0, 1};
    bool changed = false;
    if (explicitRotation) {
        std::memcpy(quaternion, explicitRotation, sizeof(quaternion));
        changed = takeover || std::memcmp(record->boneTable[bone].rotQuat, quaternion, sizeof(quaternion));
    } else if (whole) {
        readout.cacheMask = 7u;
        changed = takeover || std::memcmp(record->boneTable[bone].rotQuat, quaternion, sizeof(quaternion));
    } else if (!takeover && readout.angleState[axis] == 0.0f) {
        // Keep unrelated angle precision and redo for a real zero-axis no-op.
        readout.cacheMask = 1u << axis;
    } else {
        if (const auto result = RotationTarget(app, axis, source, quaternion)) return result;
        auto& math = d3dx::Get();
        if (!math.matrixRotationQuaternion) return MMS_E_NOT_READY;
        d3dx::D3DXMATRIXF matrix{}; math.matrixRotationQuaternion(&matrix, quaternion);
        for (const auto& row : matrix.m) for (float value : row)
            if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        const auto order = bone_euler::Get(model, bone);
        readout.degrees = order == bone_euler::kDefault
            ? ui::BoneRotationDegreesFromMatrix(matrix) : bone_euler::Degrees(matrix, order);
        for (float value : readout.degrees) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        readout.cacheMask = 7u;
        changed = takeover || std::memcmp(record->boneTable[bone].rotQuat, quaternion, sizeof(quaternion));
    }
    if (!readout.Current(app)) return MMS_E_STALE;
    if (changed) {
        if (!PoseMenuReady(app)) return MMS_E_NOT_READY;
        if (auto status = CaptureLegacyPoseUndo(app, model, &bone, 1)) return status;
        std::memcpy(record->boneTable[bone].rotQuat, quaternion, sizeof(quaternion));
        record->bonePhysicsState[bone] = 1;
    }
    if (readout.Seal(app)) {
        bake::ScopedUiInputGate gate;
        if (changed) readout.PublishLegacy(app);
        readout.Replace(app);
    }
    return MMS_OK;
}
}

bool HasBoneBatch(MMDApp& app) noexcept {
    if (app.CameraMode() || app.SelectedModelSlot() >= kModelSlotCount) return false;
    const auto* model = mdl::Mdl(app.SelectedModel());
    if (!model || !model->boneSelection || !model->boneTable) return false;
    unsigned selected = 0;
    for (unsigned i = 0; i < model->boneCount; ++i)
        if (model->boneSelection[i] && ++selected == 2) return true;
    return false;
}

int BoneReadoutIndex(const mdl::ModelRecord& model) noexcept {
    const int active = model.selectedBone;
    const bool hasActive = active >= 0 && unsigned(active) < model.boneCount;
    if (hasActive && (!model.boneSelection || model.boneSelection[active])) return active;
    int first = -1;
    if (model.boneSelection) for (unsigned i = 0; i < model.boneCount; ++i) {
        if (!model.boneSelection[i]) continue;
        if (first >= 0) return first;
        first = static_cast<int>(i);
    }
    return hasActive ? active : -1;
}

MmsResult ApplyBoneBatch(MMDApp& app, const BoneBatchInput& input) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!PoseMenuReady(app) || app.sceneRecoveryPending || !HasBoneBatch(app)) return MMS_E_NOT_READY;
        auto* const bound = BoundNativePoseHistory(&app);
        auto* const history = bound ? bound : NativeHistory(&app);
        if (history) if (auto status = history->CheckNativeEdit()) return status;
        auto* raw = app.SelectedModel();
        auto& model = *mdl::Mdl(raw);
        if (!model.bonePhysicsState) return MMS_E_NOT_READY;
        const auto supplied = [](const auto& values) {
            return std::any_of(values.begin(), values.end(), [](const auto& v) { return v.has_value(); });
        };
        const bool editRotation = supplied(input.rotation);
        auto& math = d3dx::Get();
        if (editRotation && !input.quaternion &&
            (!math.Load() || !math.matrixRotationQuaternion)) return MMS_E_NOT_READY;
        struct Pose {
            std::array<float, 3> position;
            std::array<float, 4> rotation;
        };
        std::vector<int> indices;
        std::vector<Pose> targets;
        const bool editScale = input.scaleAxis >= 0;
        if (editScale && (input.scaleAxis > 2 || input.scale <= 0 || !std::isfinite(input.scale)))
            return MMS_E_ARGUMENT;
        auto scaleValues = editScale ? bone_scale::PoseValues(raw) : bone_scale::Values{};
        bool scaleChanged = false;
        for (unsigned i = 0; i < model.boneCount; ++i) {
            if (!model.boneSelection[i]) continue;
            const auto& bone = model.boneTable[i];
            Pose target;
            std::copy_n(bone.trans, 3, target.position.begin());
            std::copy_n(bone.rotQuat, 4, target.rotation.begin());
            bool changed = false;
            if (BonePoseChannelAllowed(model, i, false)) {
                for (int axis = 0; axis < 3; ++axis) if (input.position[axis]) {
                    const float value = input.resetPosition ? 0.f :
                        *input.position[axis];
                    if (!std::isfinite(value)) return MMS_E_ARGUMENT;
                    changed |= value != target.position[axis] || PhysicsResetTakeover(app, model, i) ||
                               (input.resetPosition && MarkPositionReset(app,history,model,i));
                    target.position[axis] = value;
                }
            }
            if (editRotation && BonePoseChannelAllowed(model, i, true)) {
                bool different = false;
                if (input.quaternion) {
                    for (int axis = 0; axis < 4; ++axis) if (input.rotation[axis]) {
                        different |= *input.rotation[axis] != target.rotation[axis];
                        target.rotation[axis] = *input.rotation[axis];
                    }
                    if (different && !rotation_edit::Normalize(target.rotation.data())) return MMS_E_ARGUMENT;
                } else {
                    d3dx::D3DXMATRIXF matrix{};
                    math.matrixRotationQuaternion(&matrix, bone.rotQuat);
                    const auto order = bone_euler::Get(raw, i);
                    auto angles = order == bone_euler::kDefault ?
                        ui::BoneRotationDegreesFromMatrix(matrix) : bone_euler::Degrees(matrix, order);
                    for (int axis = 0; axis < 3; ++axis) if (input.rotation[axis]) {
                        different |= *input.rotation[axis] != angles[axis];
                        angles[axis] = *input.rotation[axis];
                    }
                    if (different && !bone_euler::Compose(order, angles, target.rotation.data())) return MMS_E_ARGUMENT;
                }
                changed |= different || PhysicsResetTakeover(app, model, i);
            }
            if (editScale) {
                bone_scale::Matrix scale;
                if (auto status = ScaleTarget(app, raw, i, input.scaleAxis, scale, input.scale)) return status;
                if (scale != bone_scale::Pose(raw, i)) {
                    if (bone_scale::Identity(scale)) scaleValues.erase(i);
                    else scaleValues.insert_or_assign(i, scale);
                    changed = scaleChanged = true;
                }
            }
            if (changed) {
                indices.push_back(static_cast<int>(i));
                targets.push_back(target);
            }
        }
        if (indices.empty()) return MMS_OK;
        NativePoseScope scope;
        SharedHistory::BudgetExceeded budget;
        const auto slot = app.SelectedModelSlot();
        std::unique_ptr<bone_scale::PoseStorageLease> scaleLease;
        if (history) {
            if (scaleChanged) scaleLease = bone_scale::PoseStorageLease::Prepare(raw);
            if (auto status = scope.Begin(app, *history, slot, kBonePoseBatchHistoryLabel, SharedHistory::NativeIntent::Adjustment, bound ? nullptr : &budget)) return status;
        } else if (auto status = CaptureLegacyPoseUndo(app, raw, indices.data(), indices.size())) return status;
        if (scaleChanged && !bone_scale::ExchangePoseValues(raw, scaleValues)) return MMS_E_STALE;
        for (std::size_t i = 0; i < indices.size(); ++i) {
            auto& bone = model.boneTable[indices[i]];
            std::copy(targets[i].position.begin(), targets[i].position.end(), bone.trans);
            std::copy(targets[i].rotation.begin(), targets[i].rotation.end(), bone.rotQuat);
            model.bonePhysicsState[indices[i]] = 1;
        }
        if (history) {
            bool changed = false;
            if (auto status = scope.Commit(changed)) return status;
            if (changed) {
                if (!bound && (history->Mode() == SharedHistory::RecordingMode::AllOperations || budget.limitBytes))
                    DiscardOrdinaryTimelineRedo(app, int(slot));
                PublishBoundPoseEdit(app, *history);
                if (budget.limitBytes) {
                    runtime_log::Trace("BONE_BATCH without undo: history bytes required=%llu limit=%llu",
                        budget.requiredBytes, budget.limitBytes);
                    background_save::SetStatus(&app, background_save::Status::BonePoseUndoBudgetExceeded);
                }
            }
        } else {
            app.SceneModified() = app.RecordedFrameCountByte1() = 1;
            bake::ScopedUiInputGate gate;
            EnableWindow(GetDlgItem(app.MainWindow(), panel::kUndoButton), TRUE);
            EnableWindow(GetDlgItem(app.MainWindow(), panel::kRedoButton), FALSE);
            updates::RequestViewport(&app, false);
            if (g_Block == &app) RefreshBoundPoseReadout(app);
        }
        return MMS_OK;
    });
}

void ApplyQuaternionPose(MMDApp* app, const float* quaternion) noexcept {
    Boundary([&]() -> MmsResult {
        if (!app || !PoseMenuReady(*app)) return MMS_E_NOT_READY;
        auto* history = BoneCommandHistory(app);
        if (!history) return ResetUnboundRotation(*app, -1, NativePoseAxisSource::MainWindow, quaternion);
        auto* model = mdl::Mdl(app->SelectedModel());
        const int index = model->selectedBone;
        if (!model->boneTable || !model->bonePhysicsState || index < 0 ||
            unsigned(index) >= model->boneCount) return MMS_E_NOT_READY;
        NativePoseScope scope;
        if (!PhysicsResetTakeover(*app, *model, index) &&
            !std::memcmp(model->boneTable[index].rotQuat, quaternion, sizeof(float) * 4)) return MMS_OK;
        if (auto result = scope.BeginBoneCommand(*app, *history, "Edit bone quaternion")) return result;
        std::memcpy(model->boneTable[index].rotQuat, quaternion, sizeof(float) * 4);
        model->bonePhysicsState[index] = 1;
        bool changed = false;
        if (auto result = scope.Commit(changed)) return result;
        if (changed) scope.PublishBoneCommand(*app, *history);
        return MMS_OK;
    });
}

struct BoneNumericEdit::Impl {
    MMDApp& app;
    SharedHistory* history;
    std::uint64_t revision = 0, scene = 0, binding = 0;
    MmsObjectRef object{};
    unsigned slot = 0, count = 0;
    int bone = -1, parent = -1, frame = 0;
    unsigned char* model = nullptr;
    mdl::BoneRecord* bones = nullptr;
    unsigned char* flags = nullptr;
    unsigned char dirty = 0;
    std::array<float, 3> position{};
    std::array<float, 4> rotation{};
    std::array<float, 6> values{};
    bool quaternionInput = false;
    std::vector<unsigned char> selection;
    bone_euler::Order eulerOrder = bone_euler::kDefault;
    bone_scale::Matrix scale;
    Impl(MMDApp& a, SharedHistory& h) : app(a), history(&h) {}
    bool Current() const {
        // Test the binding and stable membership before following any saved
        // native pointer. A modal loop can replace the entire scene/runtime.
        if (BoneCommandHistory(&app) != history || BoundNativePoseGeneration(&app) != binding ||
            app.SceneGeneration() != scene || !PoseMenuReady(app) || app.sceneRecoveryPending ||
            app.SelectedModelSlot() != slot || app.CurrentFrame() != frame ||
            app.ModelSlot(slot) != model || !SceneObjectPresent(model, object.id)) return false;
        const auto live = SceneObjectIdentity(model);
        if (live.generation != object.generation) return false;
        std::uint64_t now = 0;
        if (history->Revision(now) != MMS_OK || now != revision) return false;
        const auto* record = mdl::Mdl(model);
        if (!selection.empty() && (!record->boneSelection || record->boneCount != selection.size() ||
            !std::equal(selection.begin(), selection.end(), record->boneSelection))) return false;
        if (bone_euler::Get(model, bone) != eulerOrder ||
            record->boneTable != bones || record->bonePhysicsState != flags || record->boneCount != count ||
            record->selectedBone != bone || bones[bone].parent != parent || flags[bone] != dirty ||
            std::memcmp(bones[bone].trans, position.data(), sizeof(position)) ||
            std::memcmp(bones[bone].rotQuat, rotation.data(), sizeof(rotation)) ||
            bone_scale::Pose(model, bone) != scale) return false;
        return true;
    }
};
BoneNumericEdit::BoneNumericEdit() = default;
BoneNumericEdit::~BoneNumericEdit() = default;
std::array<float, 6> BoneNumericEdit::Values() const noexcept { return impl_ ? impl_->values : std::array<float, 6>{}; }
std::array<float, 7> BoneNumericEdit::QuaternionValues() const noexcept {
    if (!impl_) return {};
    return {impl_->values[0], impl_->values[1], impl_->values[2], impl_->rotation[0],
            impl_->rotation[1], impl_->rotation[2], impl_->rotation[3]};
}
MmsResult BoneNumericEdit::Begin(MMDApp& app, SharedHistory& history, bool quaternion) noexcept {
    if (impl_) return MMS_E_BUSY;
    return Boundary([&]() -> MmsResult {
        if (BoneCommandHistory(&app) != &history || !PoseMenuReady(app) || app.sceneRecoveryPending) return MMS_E_NOT_READY;
        if (const auto result = history.CheckNativeEdit()) return result;
        auto* record = mdl::Mdl(app.SelectedModel());
        if (!record || !record->boneTable || !record->bonePhysicsState || record->selectedBone < 0 ||
            static_cast<unsigned>(record->selectedBone) >= record->boneCount) return MMS_E_NOT_READY;
        auto& math = d3dx::Get();
        if (!math.Load() || !math.matrixRotationQuaternion || !math.rotX || !math.rotY ||
            !math.rotZ || !math.multiply || !math.quatFromMatrix) return MMS_E_NOT_READY;
        auto next = std::make_unique<Impl>(app, history);
        next->scene = app.SceneGeneration(); next->binding = BoundNativePoseGeneration(&app);
        next->quaternionInput = quaternion;
        if (const auto result = history.Revision(next->revision)) return result;
        next->slot = app.SelectedModelSlot(); next->frame = app.CurrentFrame();
        next->model = app.SelectedModel(); next->object = SceneObjectIdentity(next->model);
        next->bone = record->selectedBone; next->count = record->boneCount;
        if (record->boneSelection)
            next->selection.assign(record->boneSelection, record->boneSelection + record->boneCount);
        next->eulerOrder = bone_euler::Get(next->model, next->bone);
        next->bones = record->boneTable; next->flags = record->bonePhysicsState;
        const auto& bone = record->boneTable[next->bone]; next->parent = bone.parent;
        next->dirty = next->flags[next->bone]; next->scale = bone_scale::Pose(next->model, next->bone);
        std::memcpy(next->position.data(), bone.trans, sizeof(next->position));
        std::memcpy(next->rotation.data(), bone.rotQuat, sizeof(next->rotation));
        for (float value : next->position) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        for (float value : next->rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        if (!bone_scale::Valid(next->scale)) return MMS_E_ARGUMENT;
        d3dx::D3DXMATRIXF matrix{}; math.matrixRotationQuaternion(&matrix, bone.rotQuat);
        for (const auto& row : matrix.m) for (float value : row) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        constexpr float toDegrees = 180.0f / 3.14159265358979323846f;
        const float x = std::asin(std::clamp(-matrix.m[2][1], -1.0f, 1.0f));
        float y = 0, z = 0;
        if (std::fabs(std::cos(x)) > 1e-6f) {
            y = std::atan2(matrix.m[2][0], matrix.m[2][2]);
            z = std::atan2(matrix.m[0][1], matrix.m[1][1]);
        } else y = std::atan2(-matrix.m[0][2], matrix.m[0][0]);
        for (int axis = 0; axis < 3; ++axis) next->values[axis] = next->position[axis];
        next->values[3] = x * toDegrees; next->values[4] = -y * toDegrees; next->values[5] = -z * toDegrees;
        for (float value : next->values) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        impl_ = std::move(next); return MMS_OK;
    });
}
MmsResult BoneNumericEdit::Apply(const std::array<float, 6>& values) noexcept {
    return ApplyValues(values, nullptr);
}
MmsResult BoneNumericEdit::ApplyQuaternion(const std::array<float, 7>& values) noexcept {
    std::array<float, 6> first{};
    std::copy_n(values.begin(), first.size(), first.begin());
    return ApplyValues(first, values.data() + 3);
}
MmsResult BoneNumericEdit::ApplyEuler(const std::array<float, 3>& position,
    const std::array<float, 4>& rotation, bone_euler::Order order) noexcept {
    const std::array<float, 6> values{position[0], position[1], position[2]};
    return ApplyValues(values, rotation.data(), &order);
}
MmsResult BoneNumericEdit::ApplyValues(const std::array<float, 6>& values,
    const float* quaternion, const bone_euler::Order* order) noexcept {
    if (!impl_) return MMS_E_NOT_READY;
    auto session = std::move(impl_);
    return Boundary([&]() -> MmsResult {
        if (BoneCommandHistory(&session->app) != session->history) return MMS_E_STALE;
        if (const auto result = session->history->CheckNativeEdit()) return result;
        if (!session->Current()) return MMS_E_STALE;
        for (float value : values) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        auto position = session->position;
        auto rotation = session->rotation;
        // Preserve untouched components exactly, including the original
        // quaternion when the dialog's Euler values were not edited.
        for (int axis = 0; axis < 3; ++axis) if (values[axis] != session->values[axis])
            position[axis] = values[axis];
        if ((quaternion && !order) != session->quaternionInput) return MMS_E_ARGUMENT;
        if (quaternion) {
            std::copy_n(quaternion, rotation.size(), rotation.begin());
            if (rotation != session->rotation && !rotation_edit::Normalize(rotation.data())) return MMS_E_ARGUMENT;
        } else if (values[3] != session->values[3] || values[4] != session->values[4] || values[5] != session->values[5]) {
            constexpr float toRadians = 3.14159265358979323846f / 180.0f;
            auto& math = d3dx::Get(); d3dx::D3DXMATRIXF result{}, temporary{};
            math.rotZ(&result, -values[5] * toRadians); math.rotX(&temporary, values[3] * toRadians);
            math.multiply(&result, &result, &temporary); math.rotY(&temporary, -values[4] * toRadians);
            math.multiply(&result, &result, &temporary); math.quatFromMatrix(rotation.data(), &result);
        }
        for (float value : position) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        for (float value : rotation) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
        const bool orderChanged = order && *order != session->eulerOrder;
        const auto saveOrder = [&] { return bone_euler::Set(session->model, session->bone, *order); };
        if (position == session->position && rotation == session->rotation) {
            if (!orderChanged) return MMS_OK;
            if (!saveOrder()) return MMS_E_MEMORY;
            session->app.SceneModified() = 1;
            RefreshBoundPoseReadout(session->app);
            return MMS_OK;
        }
        NativePoseScope scope;
        if (const auto result = scope.BeginBoneCommand(session->app, *session->history, "Edit bone numeric pose")) return result;
        const bool reserveOrder = orderChanged && *order != bone_euler::kDefault;
        if (reserveOrder && !saveOrder()) return MMS_E_MEMORY;
        std::memcpy(session->bones[session->bone].trans, position.data(), sizeof(position));
        std::memcpy(session->bones[session->bone].rotQuat, rotation.data(), sizeof(rotation));
        session->flags[session->bone] = 1;
        bool changed = false;
        if (const auto result = scope.Commit(changed)) {
            if (reserveOrder) bone_euler::Set(session->model, session->bone, session->eulerOrder);
            return result;
        }
        if (orderChanged && !reserveOrder) saveOrder();
        if (changed) scope.PublishBoneCommand(session->app, *session->history);
        return MMS_OK;
    });
}
bool TryResetBoundPoseAxis(MMDApp* app, NativePoseAxisKind kind, int axis,
                          NativePoseAxisSource source) noexcept {
    if (!app) return false;
    if (HasBoneBatch(*app)) {
        const bool quaternion = kind == NativePoseAxisKind::Rotation && rotation_edit::QuaternionInput();
        if (axis < 0 || axis >= (quaternion ? 4 : 3)) return true;
        BoneBatchInput input;
        input.quaternion = quaternion;
        int id = 0;
        if (kind == NativePoseAxisKind::Position) {
            input.position[axis] = 0;
            input.resetPosition = true;
            id = panel::kReadoutPosXEdit + axis;
        } else if (kind == NativePoseAxisKind::Rotation) {
            input.rotation[axis] = axis == 3 ? 1.f : 0.f;
            id = panel::kReadoutRotXEdit + axis;
        } else {
            input.scaleAxis = axis;
            constexpr int ids[]{panel::kReadoutScaleXEdit, panel::kReadoutScaleYEdit, panel::kReadoutScaleZEdit};
            id = ids[axis];
        }
        const HWND owner = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
        SendDlgItemMessageA(owner, id, EM_SETMODIFY, FALSE, 0);
        ApplyBoneBatch(*app, input);
        if (g_Block == app) RefreshBoundPoseReadout(*app);
        return true;
    }
    if (app->CameraMode()) {
        if (kind == NativePoseAxisKind::Position) {
            auto* bound = BoundNativePoseHistory(app);
            auto* history = bound ? bound : NativeHistory(app);
            if (!history) return false;
            if (axis < 0 || axis > 2) return true;
            if (history->CheckNativeNavigation() != MMS_OK) return true;
            const auto binding = bound ? BoundNativePoseGeneration(app) : 0;
            const auto pool = mdl::KeyPoolIdentity(app->CameraKeys()); const auto frame = app->CurrentFrame();
            bool changed = false;
            const auto result = ApplyBoundCameraField(*app, unsigned(axis), 0.0f, changed);
            // Camera publication already sends its normal hints. Recheck the
            // context after those callbacks before replacing one pending edit.
            const bool sameHistory = bound
                ? (BoundNativePoseHistory(app) == history && BoundNativePoseGeneration(app) == binding)
                : (!BoundNativePoseHistory(app) && NativeHistory(app) == history);
            if (result == MMS_OK && sameHistory &&
                app->CameraMode() && mdl::KeyPoolIdentity(app->CameraKeys()) == pool && app->CurrentFrame() == frame &&
                app->CameraPositionAxis(axis) == 0) {
                bake::ScopedUiInputGate gate; ReplacePositionDraft(*app, axis);
            }
            return true;
        }
        if (kind == NativePoseAxisKind::Rotation)
            return TryResetBoundCameraField(app, axis >= 0 && axis < 3 ?
                unsigned(axis) + (kind == NativePoseAxisKind::Rotation ? 3u : 0u) : 7u);
        return false;
    }
    auto* history = BoneCommandHistory(app);
    if (!history) return false;
    bool changed = false;
    RotationResetReadout readout;
    NativePoseScope scope;
    const auto result = Boundary([&] { return ResetAxis(*app, *history, kind, axis, source, changed, readout, scope); });
    if (result == MMS_OK) {
        const bool replaceRotation = kind == NativePoseAxisKind::Rotation && readout.Seal(*app);
        bake::ScopedUiInputGate gate;
        if (kind == NativePoseAxisKind::Position) ReplacePositionDraft(*app, axis);
        if (kind == NativePoseAxisKind::Scale) {
            constexpr int ids[]{panel::kReadoutScaleXEdit, panel::kReadoutScaleYEdit, panel::kReadoutScaleZEdit};
            const auto owner = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
            const auto edit = GetDlgItem(owner, ids[axis]);
            SendMessageA(edit, EM_SETMODIFY, FALSE, 0);
            ui::SetReadoutTextIfChangedA(edit, "1.00");
        }
        if (changed) scope.PublishBoneCommand(*app, *history, kind == NativePoseAxisKind::Rotation ?
            HistoryEffects::ProjectData | HistoryEffects::Viewport : HistoryEffects::All);
        if (replaceRotation) readout.Replace(*app);
    }
    return true;
}
bool TryResetBoundBoneRotation(MMDApp* app) noexcept {
    if (!app || app->CameraMode() != 0) return false;
    auto* history = BoneCommandHistory(app);
    if (!history) return false;
    RotationResetReadout readout;
    NativePoseScope scope;
    bool changed = false;
    const auto result = Boundary([&]() -> MmsResult {
        if (!PoseMenuReady(*app)) return MMS_E_NOT_READY;
        if (const auto result = history->CheckNativeNavigation()) return result;
        if (const auto result = history->CheckNativeEdit()) return result;
        auto* model = mdl::Mdl(app->SelectedModel());
        if (!model || !model->boneTable || !model->bonePhysicsState || model->selectedBone < 0 ||
            static_cast<unsigned>(model->selectedBone) >= model->boneCount) return MMS_E_NOT_READY;
        const auto bone = model->selectedBone;
        const bool takeover = PhysicsResetTakeover(*app, *model, bone);
        if (const auto result = readout.Prepare(*app, *history, rotation_edit::QuaternionInput() ? 15u : 7u)) return result;
        readout.cacheMask = 7u;
        constexpr float identity[4]{0, 0, 0, 1};
        // Without a physics takeover an identity pose is a no-op even when its
        // unregistered flag is clear; do not manufacture a history step just by
        // changing that flag. Taking a bone over from the physical readout is
        // that step.
        if (!takeover && !std::memcmp(model->boneTable[bone].rotQuat, identity, sizeof(identity))) return MMS_OK;
        if (const auto result = scope.BeginBoneCommand(*app, *history, "Reset bone rotation")) return result;
        std::memcpy(model->boneTable[bone].rotQuat, identity, sizeof(identity));
        model->bonePhysicsState[bone] = 1;
        if (const auto result = scope.Commit(changed)) return result;
        return MMS_OK;
    });
    if (result == MMS_OK) {
        const bool replaceRotation = readout.Seal(*app);
        bake::ScopedUiInputGate gate;
        if (changed) scope.PublishBoneCommand(*app, *history, HistoryEffects::ProjectData | HistoryEffects::Viewport);
        if (replaceRotation) readout.Replace(*app);
    }
    return true;
}
bool TryResetUnboundBoneRotationAxis(MMDApp* app, int axis, NativePoseAxisSource source) noexcept {
    if (!app || app->CameraMode() || BoundNativePoseHistory(app)) return false;
    if (axis < 0 || axis > 2) return true;
    Boundary([&] { return ResetUnboundRotation(*app, axis, source); });
    return true;
}
bool TryResetUnboundBoneRotation(MMDApp* app) noexcept {
    if (!app || app->CameraMode() || BoundNativePoseHistory(app)) return false;
    Boundary([&] { return ResetUnboundRotation(*app, -1, NativePoseAxisSource::MainWindow); });
    return true;
}
}
#endif
