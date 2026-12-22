#pragma once
#include "mikumikustudio/model.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/bone_key_pool.hpp"
#include "../src/plugins/history_runtime.hpp"
#include "../src/plugins/native_object_commands.hpp"
#include "mikumikustudio/background_save.hpp"
#endif
#include <array>
#include <cmath>
#include <cstring>

// World x view composite plus projection, exactly as the viewport receives
// them. SetupFrameWorldTransform is the read-only frame builder, so comparing
// this composite compares what the user actually sees.
inline std::array<float, 32> CaptureViewState(mikumikustudio::MMDApp* app, const char* label) {
    using namespace mikumikustudio;
    float focus[3]{};
    ResolveFrameFocus(app, static_cast<int>(app->CameraReferenceMode()), focus);
    SetupFrameWorldTransform(app);
    D3DMATRIX world{}, view{}, projection{};
    auto* device = app->Renderer()->device;
    device->GetTransform(D3DTS_WORLD, &world);
    device->GetTransform(D3DTS_VIEW, &view);
    device->GetTransform(D3DTS_PROJECTION, &projection);
    const auto rect = app->ViewportRect();
    std::printf("LOAD_VIEW %s mode=%u track=%u reference=%d camera=%.5f,%.5f,%.5f eye=%.5f,%.5f,%.5f focus=%.5f,%.5f,%.5f worldY=%.5f viewY=%.5f aspect=%.5f projection=%.5f,%.5f rect=%ld,%ld,%ld,%ld\n",
        label, unsigned(app->CameraMode()), unsigned(app->state.followCameraEnabled),
        int(app->CameraReferenceMode()), app->CameraPositionX(), app->CameraPositionY(), app->CameraPositionZ(),
        app->ViewOffsetX(), app->ViewOffsetY(), app->CameraDistance(), focus[0], focus[1], focus[2],
        world._42, view._42, app->Renderer()->aspectRatio, projection._11, projection._22,
        rect.left, rect.top, rect.right, rect.bottom);
    std::array<float, 32> result{};
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column) {
            for (int k = 0; k < 4; ++k)
                result[row * 4 + column] += world.m[row][k] * view.m[k][column];
            result[16 + row * 4 + column] = projection.m[row][column];
        }
    return result;
}

// The rendered framing is the world x view composite; the projection may
// change with the panel layout without moving the image.
inline bool SameFraming(const std::array<float, 32>& expected,
                        const std::array<float, 32>& current,
                        float tolerance = 0.0001f) {
    for (std::size_t i = 0; i < 16; ++i)
        if (!std::isfinite(current[i]) || std::abs(expected[i] - current[i]) > tolerance)
            return false;
    return true;
}

#if !MMD_ORIGINAL_PROFILE
inline void CheckEditorModelLoadView(mikumikustudio::MMDApp* app, const wchar_t* modelPath) {
    using namespace mikumikustudio;
    const auto import = [&] {
        MmsResult result = MMS_E_FAILED;
        Check(plugins::TryImportModelWithHistory(app, modelPath, false, result),
              "ordinary editor history handles the model import");
        if (result != MMS_OK) std::printf("Editor import result=%d\n", int(result));
        Check(result == MMS_OK, "ordinary editor history commits the model import");
    };
    Check(app->CameraMode() && !app->ModelSlot(0), "start in the empty camera panel");
    app->state.followCameraEnabled = 0;
    app->ViewOffsetX() = 3.25f;
    app->ViewOffsetY() = -4.5f;
    app->CameraDistance() = -61.25f;
    app->state.coordinateSystem = 2;
    HandleWindowSize(app);
    const auto cameraPanel = CaptureViewState(app, "editor-camera-before");
    const float cameraX = app->CameraPositionX();
    const float cameraY = app->CameraPositionY();
    const float cameraZ = app->CameraPositionZ();
    import();
    Check(!app->CameraMode() && app->SelectedModelSlot() == 0 && app->SelectedModel() &&
          app->state.coordinateSystem == 0, "first editor import enters the model panel");
    Check(SameFraming(cameraPanel, CaptureViewState(app, "editor-after-import")),
          "the first editor import keeps the framing the camera panel showed");
    Check(std::abs(app->ViewOffsetX() - (3.25f + cameraX)) < 0.0001f &&
          std::abs(app->ViewOffsetY() - (-4.5f + cameraY)) < 0.0001f &&
          std::abs(app->CameraDistance() - (-61.25f + cameraZ)) < 0.0001f,
          "the first editor import carries the free-view eye onto the model pivot");

    const auto first = app->ModelSlot(0);
    app->state.coordinateSystem = 2;
    import();
    Check(!app->CameraMode() && app->SelectedModelSlot() == 1 && app->SelectedModel() &&
          app->SelectedModel() != first && app->ModelSlot(0) == first && app->state.coordinateSystem == 2,
          "second editor import selects the new model and preserves model coordinates");

    SendDlgItemMessageW(app->MainWindow(), panel::kMainComboModel, CB_SETCURSEL, 0, 0);
    ApplyModelComboSelection(app);
    Check(app->CameraMode(), "switch to the camera panel before tracked import");
    app->state.followCameraEnabled = 1;
    app->ViewOffsetX() = -2.5f;
    app->ViewOffsetY() = 6.75f;
    import();
    Check(!app->CameraMode() && app->SelectedModelSlot() == 2 && app->SelectedModel() &&
          app->ViewOffsetX() == 0 && app->ViewOffsetY() == 0,
          "tracked editor import selects the model and clears both pan offsets");
    auto* history = plugins::NativeHistory(app);
    Check(history && history->UndoCount() == 3, "three editor model imports have history");
    std::printf("MODEL_PATH_BUDGET imports=%zu bytes=%llu boneSlots=%zu morphSlots=%zu\n",
        history->UndoCount(), history->RetainedBytes(), mdl::BoneKeyCapacity(*mdl::Mdl(first)),
        mdl::MorphKeyCapacity(*mdl::Mdl(first)));
    Check(history->Configure(plugins::SharedHistory::RecordingMode::ExplicitOnly, 32, 16ull * 1024 * 1024) == MMS_OK &&
          history->UndoCount() == 3, "the small model history budget keeps three real imports");

    // The journal must never refuse a model the private loader could prepare:
    // when the undo record does not fit, the same publication is retried as an
    // unrecorded edit. Earlier undo steps survive and no new step is added.
    if (auto* journal = plugins::NativeHistory(app)) {
        using plugins::SharedHistory;
        constexpr uint64_t kTinyBudget = 256;
        Check(journal->Configure(SharedHistory::RecordingMode::ExplicitOnly, 32, kTinyBudget) == MMS_OK,
              "shrink the undo budget below one imported model");
        const auto undoBefore = journal->UndoCount();
        MmsResult overBudget = MMS_E_FAILED;
        Check(plugins::TryImportModelWithHistory(app, modelPath, false, overBudget),
              "the editor still handles an import the journal cannot record");
        if (overBudget != MMS_OK) std::printf("Over-budget editor import result=%d\n", static_cast<int>(overBudget));
        Check(overBudget == MMS_OK, "an import larger than the undo budget still loads");
        Check(journal->UndoCount() == undoBefore, "an over-budget import adds no undo step");
        Check(journal->Configure(SharedHistory::RecordingMode::ExplicitOnly, 32, 256ull * 1024 * 1024) == MMS_OK,
              "restore the undo budget after the over-budget import");
    } else {
        Check(false, "the ordinary editor import owns a shared history journal");
    }

    // Deleting a model whose removal record does not fit the journal must not
    // be refused either: the removal is published unrecorded and the status
    // strip reports that it cannot be undone.
    if (auto* journal = plugins::NativeHistory(app)) {
        using plugins::SharedHistory;
        Check(app->SelectedModel() != nullptr, "a model is selected before the over-budget delete");
        const auto slot = static_cast<unsigned>(app->SelectedModelSlot());
        constexpr uint64_t kTinyBudget = 256;
        Check(journal->Configure(SharedHistory::RecordingMode::ExplicitOnly, 32, kTinyBudget) == MMS_OK,
              "shrink the undo budget below one deleted model");
        const auto undoBefore = journal->UndoCount();
        const auto language = app->EnglishUI();
        app->EnglishUI() = kUiChinese;
        expectError = true;  // the deletion confirmation is the only expected message
        const bool handled = plugins::TryDeleteModelWithHistory(app, app->MainWindow());
        expectError = false;
        Check(handled, "the delete command handles an over-budget model");
        Check(app->ModelSlot(slot) == nullptr, "a model larger than the undo budget is still deleted");
        Check(app->CameraMode(), "deleting the edited over-budget model returns to the camera panel");
        Check(journal->UndoCount() == undoBefore, "an over-budget deletion adds no undo step");
        Check(std::wstring(background_save::StatusText(app)) == L"删除无法撤销（超出撤销预算）",
              "an over-budget deletion reports that it cannot be undone");
        app->EnglishUI() = language;
        Check(journal->Configure(SharedHistory::RecordingMode::ExplicitOnly, 32, 256ull * 1024 * 1024) == MMS_OK,
              "restore the undo budget after the over-budget delete");
    }

    // A removal that fits the journal keeps its undo step and replays it.
    if (auto* journal = plugins::NativeHistory(app)) {
        SendDlgItemMessageW(app->MainWindow(), panel::kMainComboModel, CB_SETCURSEL, 1, 0);
        ApplyModelComboSelection(app);
        Check(app->SelectedModel() != nullptr, "select a model for the recorded delete");
        const auto slot = static_cast<unsigned>(app->SelectedModelSlot());
        const auto undoBefore = journal->UndoCount();
        expectError = true;
        Check(plugins::TryDeleteModelWithHistory(app, app->MainWindow()),
              "the delete command handles a recorded removal");
        expectError = false;
        Check(app->ModelSlot(slot) == nullptr, "a recorded deletion removes the model");
        Check(journal->UndoCount() == undoBefore + 1, "a recorded deletion adds one undo step");
    }

    Check(!IsWindowVisible(app->MainWindow()), "editor import probe stays hidden");
}

// Deleting the model being edited must return to the camera panel and put the
// camera key's angle back in the viewport. The ordinary history path publishes
// the object lists itself, so the legacy 437 -> ApplyModelComboSelection(0) ->
// RebuildCameraModePanel sequence never ran: the panel published camera mode
// while the viewport kept the deleted model's free-view yaw, distance and pan
// offsets. Deletion and redo must show the camera key; each undo must recover
// the free view that was active immediately before the corresponding removal.
inline void CheckDeletedModelView(mikumikustudio::MMDApp* app, const wchar_t* modelPath) {
    using namespace mikumikustudio;
    app->EnglishUI() = kUiEnglish;
    app->state.followCameraEnabled = 0;
    const auto import = [&] {
        MmsResult result = MMS_E_FAILED;
        Check(plugins::TryImportModelWithHistory(app, modelPath, false, result),
              "the ordinary history handles the model import");
        Check(result == MMS_OK, "the ordinary history commits the model import");
    };
    const auto remove = [&] {
        expectError = true;  // the deletion confirmation is the only expected message
        const bool handled = plugins::TryDeleteModelWithHistory(app, app->MainWindow());
        expectError = false;
        Check(handled, "the delete command handles the model removal");
    };
    const auto modelCount = [&] {
        unsigned count = 0;
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot)
            count += app->ModelSlot(slot) != nullptr;
        return count;
    };
    Check(app->CameraMode() && modelCount() == 0, "start in the empty camera panel");
    app->CurrentFrame() = 0;
    auto* cameraKeys = app->CameraKeys();
    Check(cameraKeys != nullptr && cameraKeys[0].frame == 0, "frame zero owns the camera key");
    // A camera angle distinct from every free view this probe sets below.
    cameraKeys[0].target[0] = 0.30f;
    cameraKeys[0].target[1] = -0.15f;
    cameraKeys[0].target[2] = 0.05f;
    cameraKeys[0].distance = -61.25f;
    cameraKeys[0].fov = 39;
    cameraKeys[0].perspective = 0;
    cameraKeys[0].eye[0] = 2.5f;
    cameraKeys[0].eye[1] = 9.0f;
    cameraKeys[0].eye[2] = -3.5f;
    ReloadModels(app);
    HandleWindowSize(app);
    const auto cameraPanel = CaptureViewState(app, "deleted-camera-panel");
    const auto checkProjection = [](const std::array<float, 32>& expected, const std::array<float, 32>& actual) {
        for (size_t i = 16; i < actual.size(); ++i)
            Check(std::isfinite(actual[i]) && std::abs(expected[i] - actual[i]) < 0.0001f,
                  "the viewport's projection matrix matches the pre-transition view");
    };
    const auto authoredKey = cameraKeys[0];
    const auto checkCameraKey = [&] {
        const auto& key = app->CameraKeys()[0];
        Check(key.distance == authoredKey.distance && key.fov == authoredKey.fov &&
              key.perspective == authoredKey.perspective && key.parentModel == authoredKey.parentModel &&
              key.parentBone == authoredKey.parentBone &&
              std::memcmp(key.eye, authoredKey.eye, sizeof key.eye) == 0 &&
              std::memcmp(key.target, authoredKey.target, sizeof key.target) == 0 &&
              std::memcmp(key.interpolation, authoredKey.interpolation, sizeof key.interpolation) == 0,
              "model deletion history preserves the authored camera key");
    };

    import();
    Check(!app->CameraMode() && app->SelectedModel() != nullptr, "the import enters the model panel");
    const auto firstSlot = static_cast<unsigned>(app->SelectedModelSlot());
    // Rotate and pan the model free view the way the right/middle drags do.
    app->CameraYaw() = cameraKeys[0].target[0] + 0.9f;
    app->CameraPitch() = cameraKeys[0].target[1] - 0.4f;
    app->CameraRoll() = 0.15f;
    app->ViewOffsetX() = 12.5f;
    app->ViewOffsetY() = -7.25f;
    app->CameraDistance() = -23.0f;
    app->CameraFov() = 52.0f;
    app->CameraPerspective() = 1;
    const auto freeView = CaptureViewState(app, "deleted-free-view");
    Check(!SameFraming(cameraPanel, freeView), "the moved model free view differs from the camera angle");
    Check(freeView[31] == 1.0f && cameraPanel[31] == 0.0f,
          "the model editor is orthographic and the camera key is perspective");
    remove();
    Check(app->ModelSlot(firstSlot) == nullptr, "the deletion removes the edited model");
    Check(app->CameraMode(), "deleting the edited model returns to the camera panel");
    Check(app->EditMode() == ViewportEditMode::None, "the returned camera panel has no edit mode");
    const auto afterDelete = CaptureViewState(app, "deleted-camera-restored");
    Check(SameFraming(cameraPanel, afterDelete), "deleting the edited model restores the camera key's view");
    checkProjection(cameraPanel, afterDelete);
    Check(app->ViewOffsetX() == 0.0f && app->ViewOffsetY() == 0.0f &&
          app->CameraAttachmentTransformSuppressed() == 0,
          "the returned camera panel clears the free-view eye and attachment suppression");
    Check(std::abs(app->CameraDistance() - cameraKeys[0].distance) < 0.0001f &&
          std::abs(app->CameraRotation()[0] - cameraKeys[0].target[0]) < 0.0001f &&
          std::abs(app->CameraRotation()[1] - cameraKeys[0].target[1]) < 0.0001f &&
          std::abs(app->CameraRotation()[2] - cameraKeys[0].target[2]) < 0.0001f &&
          std::abs(app->CameraPositionX() - cameraKeys[0].eye[0]) < 0.0001f &&
          std::abs(app->CameraPositionY() - cameraKeys[0].eye[1]) < 0.0001f &&
          std::abs(app->CameraPositionZ() - cameraKeys[0].eye[2]) < 0.0001f,
          "the returned camera panel is the evaluated camera key");
    const auto main = app->MainWindow();
    Check(static_cast<int>(SendDlgItemMessageW(main, panel::kInterpCurveCombo, CB_GETCOUNT, 0, 0)) == 7,
          "the interpolation channel list returns to the camera layout");
    Check(static_cast<int>(SendDlgItemMessageW(main, panel::kMainComboModel, CB_GETCOUNT, 0, 0)) == 1 &&
          static_cast<int>(SendDlgItemMessageW(main, panel::kMainComboModel, CB_GETCURSEL, 0, 0)) == 0,
          "combo 436 lists only the camera row and selects it");
    Check(static_cast<int>(SendDlgItemMessageW(main, panel::kRegisterScopeCombo, CB_GETCOUNT, 0, 0)) == 4,
          "the frame scope combo lists the four global rows");
    Check(static_cast<int>(SendDlgItemMessageW(main, panel::kIkChainCombo, CB_GETCOUNT, 0, 0)) == 0,
          "the model-mode IK chain selector is cleared");
    Check(IsDlgButtonChecked(main, panel::kModelVisibleCheckbox) == BST_UNCHECKED &&
          IsDlgButtonChecked(main, panel::kShadowCheckbox) == BST_UNCHECKED &&
          IsDlgButtonChecked(main, panel::kAddBlendCheckbox) == BST_UNCHECKED,
          "the model-mode toggles are cleared");
    checkCameraKey();

    const auto undoToModel = [&](const std::array<float, 32>& expected, float fov, bool orthographic) {
        SendMessageW(main, WM_COMMAND, panel::kUndoButton, 0);
        Check(!app->CameraMode() && app->SelectedModel() &&
              static_cast<unsigned>(app->SelectedModelSlot()) == firstSlot,
              "undo returns to the deleted model's editor");
        const auto restored = CaptureViewState(app, "deleted-undo-free-view");
        Check(SameFraming(expected, restored),
              "undo restores the model editor's pan, rotation and distance");
        Check(app->CameraFov() == fov && (app->CameraPerspective() != 0) == orthographic,
              "undo restores the editor's field of view and projection mode");
        checkProjection(expected, restored);
        checkCameraKey();
    };
    undoToModel(freeView, 52.0f, true);
    app->CameraYaw() += 0.3f;
    app->ViewOffsetY() += 3.0f;
    app->CameraFov() = 68.0f;
    app->CameraPerspective() = 0;
    const auto beforeRedo = CaptureViewState(app, "deleted-free-view-before-redo");
    Check(!SameFraming(freeView, beforeRedo) && beforeRedo[31] == 0.0f &&
          std::abs(beforeRedo[21] - cameraPanel[21]) > 0.01f,
          "before redo the editor uses a new angle and a different perspective field of view");
    SendMessageW(main, WM_COMMAND, panel::kRedoButton, 0);
    const auto afterRedo = CaptureViewState(app, "deleted-redo-camera");
    Check(app->CameraMode() && !app->ModelSlot(firstSlot) &&
          SameFraming(cameraPanel, afterRedo),
          "redo deletes the model and displays the camera key again");
    checkProjection(cameraPanel, afterRedo);
    checkCameraKey();
    undoToModel(beforeRedo, 68.0f, false);

    // The same transition must hold when another model stays in the scene:
    // deleting the edited model selects the camera row, not the other model.
    const auto keptSlot = static_cast<unsigned>(app->SelectedModelSlot());
    import();
    Check(!app->CameraMode() && app->SelectedModel() != nullptr &&
          static_cast<unsigned>(app->SelectedModelSlot()) != keptSlot,
          "the second of two imports selects the new model");
    const auto secondSlot = static_cast<unsigned>(app->SelectedModelSlot());
    app->CameraYaw() = cameraKeys[0].target[0] - 0.7f;
    app->ViewOffsetX() = -9.5f;
    app->CameraDistance() = -31.0f;
    remove();
    std::printf("DELETED_VIEW kept=%u removed=%u count=%u camera=%u\n",
        keptSlot, secondSlot, modelCount(), unsigned(app->CameraMode()));
    Check(app->ModelSlot(secondSlot) == nullptr && modelCount() == 1 &&
          app->ModelSlot(keptSlot) != nullptr,
          "only the edited model leaves when another remains");
    Check(app->CameraMode(), "deleting the edited model returns to the camera panel with another model present");
    Check(SameFraming(cameraPanel, CaptureViewState(app, "deleted-camera-restored-two")),
          "the camera key's view is restored with another model present");
    Check(static_cast<int>(SendDlgItemMessageW(main, panel::kMainComboModel, CB_GETCOUNT, 0, 0)) == 2 &&
          static_cast<int>(SendDlgItemMessageW(main, panel::kMainComboModel, CB_GETCURSEL, 0, 0)) == 0,
          "combo 436 keeps the camera row selected after the model count changes");
    app->CurrentFrame() = 17;
    SendMessageW(main, WM_COMMAND, panel::kUndoButton, 0);
    Check(app->CurrentFrame() == 17 && app->ModelSlot(keptSlot) &&
          app->SelectedModel() && static_cast<unsigned>(app->SelectedModelSlot()) == secondSlot,
          "undo after moving the playhead restores the model at the current frame");
    checkCameraKey();
    Check(!IsWindowVisible(app->MainWindow()), "deleted model view probe stays hidden");
}
#endif

inline void CheckModelLoadView(mikumikustudio::MMDApp* app, const wchar_t* modelPath) {
    using namespace mikumikustudio;
    const auto state = [&](const char* label) { return CaptureViewState(app, label); };
    HandleWindowSize(app);
    const auto cameraPanel = state("before-load");
    const float previousOffsetX = app->ViewOffsetX();
    const float previousOffsetY = app->ViewOffsetY();
    const float previousDistance = app->CameraDistance();
    const float cameraX = app->CameraPositionX();
    const float cameraY = app->CameraPositionY();
    const float cameraZ = app->CameraPositionZ();
    app->state.coordinateSystem = 2;
    LoadModelFile(app, modelPath, false);
    Check(app->SelectedModel() != nullptr, "load model for view consistency check");
    Check(app->CameraMode() == 0 && app->state.coordinateSystem == 0,
          "first model enters the model panel and resets camera coordinates");
    Check(SameFraming(cameraPanel, state("after-load")),
          "untracked import keeps the framing the camera panel showed");
    Check(std::abs(app->ViewOffsetX() - (previousOffsetX + cameraX)) < 0.0001f &&
          std::abs(app->ViewOffsetY() - (previousOffsetY + cameraY)) < 0.0001f &&
          std::abs(app->CameraDistance() - (previousDistance + cameraZ)) < 0.0001f,
          "untracked import carries the free-view eye onto the model pivot");
    const auto initial = state("after-load");
    const auto matches = [&](const char* label, const std::array<float,32>& expected) {
        const auto current = state(label);
        bool equal = true;
        for (std::size_t i = 0; i < initial.size(); ++i)
            equal = equal && std::isfinite(current[i]) && std::abs(expected[i] - current[i]) < 0.0001f;
        Check(equal, label);
    };
    const auto unchanged = [&](const char* label) { matches(label, initial); };
    for (int i = 0; i < 3; ++i) { app->state.messageSeen = 1; FrameDriver(app); }
    unchanged("after-frames");
    PostViewRefresh(app); unchanged("after-panel-refresh");
    SelectionReeval(app); unchanged("after-selection-refresh");
    app->CurrentFrame() = 10; ReloadModels(app); SelectionReeval(app);
    unchanged("after-frame-seek");
    app->CurrentFrame() = 0; ReloadModels(app); SelectionReeval(app);
    unchanged("after-frame-zero");
    HWND combo = GetDlgItem(app->MainWindow(), panel::kMainComboModel);
    const auto modelRow = app->MainModelComboSelection();
    SendMessageW(combo, CB_SETCURSEL, 0, 0); ApplyModelComboSelection(app);
    matches("camera-panel",cameraPanel);
    SendMessageW(combo, CB_SETCURSEL, modelRow, 0); ApplyModelComboSelection(app);
    matches("model-panel-again",cameraPanel);
    const auto first = app->SelectedModel();
    app->state.coordinateSystem = 2;
    LoadModelFile(app, modelPath, false);
    Check(app->SelectedModel() && app->SelectedModel() != first && app->state.coordinateSystem == 2,
          "second import selects the new model without entering the model panel twice");
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
    ApplyModelComboSelection(app);
    app->state.followCameraEnabled = 1;
    app->ViewOffsetX() = 3.25f;
    app->ViewOffsetY() = -4.5f;
    LoadModelFile(app, modelPath, false);
    Check(app->CameraMode() == 0 && app->SelectedModelSlot() == 2 &&
          app->ViewOffsetX() == 0.0f && app->ViewOffsetY() == 0.0f,
          "import from tracked camera panel clears both free-view pan offsets");
    Check(!IsWindowVisible(app->MainWindow()), "view consistency probe stays hidden");
}
