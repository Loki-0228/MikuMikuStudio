#pragma once
#include "mikumikustudio/model.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../src/plugins/history_runtime.hpp"
#include "../src/plugins/native_object_commands.hpp"
#include "mikumikustudio/background_save.hpp"
#endif
#include <array>
#include <cmath>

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
    // The journal must never refuse a model the private loader could prepare:
    // when the undo record does not fit, the same publication is retried as an
    // unrecorded edit. Earlier undo steps survive and no new step is added.
    if (auto* journal = plugins::NativeHistory(app)) {
        using plugins::SharedHistory;
        constexpr uint64_t kTinyBudget = 1024ull * 1024;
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
        constexpr uint64_t kTinyBudget = 1024ull * 1024;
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
