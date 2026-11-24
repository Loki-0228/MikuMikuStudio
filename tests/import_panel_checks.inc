// ===========================================================================
// Ordinary-editor model import -> model panel regression probe
// ===========================================================================
// The ordinary editor's 讀取/load button routes through
// LoadModelFileFromEditor -> plugins::TryImportModelWithHistory. Unlike the
// legacy LoadModelFile body (src/model/add_model.cpp) that plugin history path
// publishes the object lists itself, and the panel/list used to stay in the
// camera layout while the state already said "model mode". Clicking the merged
// select button (control 490) in that state is the reported crash.
//
// This probe drives the same entry point through the real hidden window, then
// (a) checks that the panel/list reached the model layout the legacy path
// produces, and (b) clicks the four mode buttons (490..493) with the real
// WM_COMMAND path while asserting the state stays self-consistent.
//
// Modes: MMS_IMPORT_PANEL_TEST=<model path> (see project_save_export_tests.cpp).
// Include after "model_load_view_checks.hpp"; the including translation unit
// supplies Check() and runs on the private desktop.
// ===========================================================================
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"

#if !MMD_ORIGINAL_PROFILE
#include "../src/plugins/native_object_commands.hpp"
#endif

#if !MMD_ORIGINAL_PROFILE
namespace mikumikustudio {
// MMS addition declared in src/window/localize_ui.cpp. There is no shared
// header for it, so every caller (command handlers and tests) declares it.
std::wstring UiControlCaption(int id, unsigned char language);
}
#endif

namespace import_panel_checks {

#if !MMD_ORIGINAL_PROFILE
using namespace mikumikustudio;

// Control ids whose enabled state the panel switch owns: the whole
// camera/accessory band, the model-band groups and the collapsed range toggles
// the two PostModelReload2 branches drive.
constexpr int kFirstControl = 400;
constexpr int kLastControl = 580;
constexpr int kControlCount = kLastControl - kFirstControl + 1;

struct PanelState {
    bool camera = true;
    std::array<unsigned char, 7> optflag{};
    int editMode = -1;
    int selectedSlot = -1;
    unsigned mainComboSelection = 0;
    int modelComboCount = 0;
    int modelComboSelection = -1;
    int interpCount = 0;
    int interpSelection = -1;
    std::array<int, 4> modeCheck{};   // 490, 491, 492, 493
    std::wstring selectCaption;
    // The private-desktop harness hides every window (ShowWindow is forced to
    // SW_HIDE), so the WS_VISIBLE style of a child is not observable here.
    // The panel switch still has to leave the same enabled-state map.
    std::array<unsigned char, kControlCount> enabled{};
    int boneListRows = 0;
    int shadowCheck = -1;             // control 440 (panel shadow toggle)
    int modelVisibleCheck = -1;       // control 439 (model visible toggle)
};

PanelState CapturePanel(MMDApp* app) {
    PanelState state;
    const HWND main = app->MainWindow();
    state.camera = app->CameraMode() != 0;
    for (int i = 0; i < 7; ++i) state.optflag[static_cast<std::size_t>(i)] = app->state.optflag[i];
    state.editMode = static_cast<int>(app->EditMode());
    state.selectedSlot = app->SelectedModelSlot();
    state.mainComboSelection = app->MainModelComboSelection();
    state.modelComboCount = static_cast<int>(SendDlgItemMessageW(main, panel::kMainComboModel, CB_GETCOUNT, 0, 0));
    state.modelComboSelection = static_cast<int>(SendDlgItemMessageW(main, panel::kMainComboModel, CB_GETCURSEL, 0, 0));
    state.interpCount = static_cast<int>(SendDlgItemMessageW(main, panel::kInterpCurveCombo, CB_GETCOUNT, 0, 0));
    state.interpSelection = static_cast<int>(SendDlgItemMessageW(main, panel::kInterpCurveCombo, CB_GETCURSEL, 0, 0));
    state.modeCheck = {static_cast<int>(IsDlgButtonChecked(main, panel::kBoneSelectRadio)),
                       static_cast<int>(IsDlgButtonChecked(main, panel::kBoxSelectRadio)),
                       static_cast<int>(IsDlgButtonChecked(main, panel::kBoneMoveRadio)),
                       static_cast<int>(IsDlgButtonChecked(main, panel::kBoneRotateRadio))};
    wchar_t caption[256]{};
    GetWindowTextW(GetDlgItem(main, panel::kBoneSelectRadio), caption, 256);
    state.selectCaption = caption;
    for (int id = kFirstControl; id <= kLastControl; ++id) {
        const HWND control = GetDlgItem(main, id);
        state.enabled[static_cast<std::size_t>(id - kFirstControl)] =
            control && IsWindowEnabled(control) ? 1 : 0;
    }
    if (auto* model = app->SelectedModel()) state.boneListRows = mdl::Mdl(model)->boneListRows;
    state.shadowCheck = IsDlgButtonChecked(main, panel::kShadowCheckbox);
    state.modelVisibleCheck = IsDlgButtonChecked(main, panel::kModelVisibleCheckbox);
    return state;
}

const char* ModeName(ViewportEditMode mode) {
    switch (mode) {
    case ViewportEditMode::None: return "None";
    case ViewportEditMode::Bone: return "Select";
    case ViewportEditMode::Light: return "Move";
    case ViewportEditMode::Camera: return "Rotate";
    case ViewportEditMode::Scale: return "Scale";
    case ViewportEditMode::BoneBox: return "BoxSelect";
    default: return "Other";
    }
}

// The check states and the merged select caption are written by
// RefreshBoneModePanel from EditMode(); they must never disagree with it.
bool ModePanelMatches(MMDApp* app, const char* where) {
    const HWND main = app->MainWindow();
    const ViewportEditMode mode = app->EditMode();
    const bool selectMode = mode == ViewportEditMode::Bone ||
                            (!MMD_ORIGINAL_PROFILE && mode == ViewportEditMode::BoneBox);
    const auto checked = [&](int id) { return IsDlgButtonChecked(main, id) == BST_CHECKED; };
    bool ok = checked(panel::kBoneSelectRadio) == selectMode;
    ok = ok && checked(panel::kBoxSelectRadio) == (mode == ViewportEditMode::Scale);
    ok = ok && checked(panel::kBoneMoveRadio) == (mode == ViewportEditMode::Light);
    ok = ok && checked(panel::kBoneRotateRadio) == (mode == ViewportEditMode::Camera);
    wchar_t caption[256]{};
    GetWindowTextW(GetDlgItem(main, panel::kBoneSelectRadio), caption, 256);
    ok = ok && std::wstring(caption) == UiControlCaption(panel::kBoneSelectRadio, app->EnglishUI());
    if (!ok) {
        std::printf("IMPORT_PANEL mode mismatch at %s: mode=%s checks=%d,%d,%d,%d caption=\"%ls\"\n",
            where, ModeName(mode), checked(panel::kBoneSelectRadio),
            checked(panel::kBoxSelectRadio), checked(panel::kBoneMoveRadio),
            checked(panel::kBoneRotateRadio), caption);
    }
    return ok;
}

// Dispatch exactly what a user click sends: WM_COMMAND with the control id in
// LOWORD and the button HWND in lParam. Kept free of anything that needs a
// destructor so the caller can guard it with SEH.
void DispatchModeClick(MMDApp* app, int id) {
    const HWND main = app->MainWindow();
    std::printf("IMPORT_PANEL click control=%d mode=%s\n", id, ModeName(app->EditMode()));
    SendMessageW(main, WM_COMMAND, MAKEWPARAM(static_cast<WORD>(id), 0),
                 reinterpret_cast<LPARAM>(GetDlgItem(main, id)));
}

bool ClickModeButton(MMDApp* app, int id) {
    __try {
        DispatchModeClick(app, id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        std::printf("IMPORT_PANEL fault control=%d code=0x%08lx\n", id, GetExceptionCode());
        return false;
    }
}

// A real radio click checks the button before the parent handles BN_CLICKED.
// When the probe dispatches WM_COMMAND directly it has to write that state
// first, otherwise the handler sees the stale check and stores "None".
void CheckRadio(MMDApp* app, int id) {
    SendMessageW(GetDlgItem(app->MainWindow(), id), BM_SETCHECK, BST_CHECKED, 0);
}

void ExpectMode(MMDApp* app, const char* where, ViewportEditMode expected) {
    Check(app->EditMode() == expected, where);
    Check(ModePanelMatches(app, where), "the mode buttons and the merged select caption follow EditMode");
}

// Run the frame loop and one synchronous main-window paint for the current
// panel/mode combination. The crash report pairs the select click with the
// following repaint, so the probe has to drive both.
void DriveFramesAndPaint(MMDApp* app) {
    for (int i = 0; i < 2; ++i) {
        app->state.messageSeen = 1;
        FrameDriver(app);
    }
    // The harness hides the window, so WM_PAINT is never dispatched by the
    // system; drive the handler directly with a real update region.
    InvalidateRect(app->MainWindow(), nullptr, FALSE);
    HandleWindowPaint(app);
}

bool SafeDriveFramesAndPaint(MMDApp* app, const char* where) {
    __try {
        DriveFramesAndPaint(app);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        std::printf("IMPORT_PANEL paint fault at %s code=0x%08lx\n", where, GetExceptionCode());
        return false;
    }
}

// The panel list is redrawn from the model state by PostLanguageSweep, exactly
// like the legacy LoadModelFile path does. Until that sweep runs, the model
// record has no display-tree rows.
void CheckModelPanelList(MMDApp* app, const char* where) {
    unsigned char* model = app->SelectedModel();
    Check(model != nullptr, "the imported model stays selected");
    if (!model) return;
    const auto& record = *mdl::Mdl(model);
    std::printf("IMPORT_PANEL %s boneListRows=%d boneListRoot=%d\n",
        where, record.boneListRows, record.boneListRowRecord[0]);
    Check(record.boneListRows >= 1, "the model panel list shows the model display tree");
}

void CheckModeButtons(MMDApp* app) {
    const HWND main = app->MainWindow();
    Check(app->SelectedModel() != nullptr, "an imported model is selected before the mode clicks");
    if (!app->SelectedModel()) return;

    // Reported sequence: the panel says camera but the model is selected, then
    // the user clicks 選擇. That click must be safe and must leave the merged
    // select state consistent.
    Check(ClickModeButton(app, panel::kBoneSelectRadio), "clicking the select mode button does not fault");
    ExpectMode(app, "select click leaves select mode", ViewportEditMode::None);
    Check(ClickModeButton(app, panel::kBoneSelectRadio), "clicking the select mode button again does not fault");
    ExpectMode(app, "second select click enters select mode", ViewportEditMode::Bone);

    // Rotate/move radio buttons: the user's click checks the radio before the
    // parent notification arrives.
    CheckRadio(app, panel::kBoneRotateRadio);
    Check(ClickModeButton(app, panel::kBoneRotateRadio), "clicking rotate mode does not fault");
    ExpectMode(app, "rotate mode is active", ViewportEditMode::Camera);
    CheckRadio(app, panel::kBoneMoveRadio);
    Check(ClickModeButton(app, panel::kBoneMoveRadio), "clicking move mode does not fault");
    ExpectMode(app, "move mode is active", ViewportEditMode::Light);
    CheckRadio(app, panel::kBoxSelectRadio);
    Check(ClickModeButton(app, panel::kBoxSelectRadio), "clicking bone scale mode does not fault");
    ExpectMode(app, "bone scale mode is active", ViewportEditMode::Scale);
    Check(!app->CameraMode(), "the mode clicks never leave the model panel");
    Check(GetDlgItem(main, panel::kBoneSelectRadio) != nullptr &&
          GetDlgItem(main, panel::kBoxSelectRadio) != nullptr,
        "the model mode buttons survive the clicks");
    Check(SafeDriveFramesAndPaint(app, "after-mode-clicks"),
        "frames and the panel repaint stay safe after the mode clicks");
    Check(app->SelectedModel() != nullptr && !app->CameraMode(),
        "the frame loop keeps the imported model selected in the model panel");
}

void ImportFromEditor(MMDApp* app, const wchar_t* path, const char* where) {
    MmsResult result = MMS_E_FAILED;
    const bool handled = plugins::TryImportModelWithHistory(app, path, false, result);
    std::printf("IMPORT_PANEL %s handled=%d result=%d\n", where, handled, static_cast<int>(result));
    Check(handled, "ordinary editor history handles the model import");
    Check(result == MMS_OK, "ordinary editor history commits the model import");
}

// Compare the two entries into the model panel control by control. The selected
// slot moves with the model count, so it is normalised before comparing.
void CheckPanelParity(const PanelState& plugin, const PanelState& legacy) {
    Check(plugin.camera == legacy.camera, "both import paths end in the model panel");
    Check(plugin.optflag == legacy.optflag, "both import paths publish the same option flags");
    Check(plugin.editMode == legacy.editMode, "both import paths store the same edit mode");
    Check(plugin.interpCount == legacy.interpCount && plugin.interpSelection == legacy.interpSelection,
        "both import paths build the same interpolation channel list");
    Check(plugin.modeCheck == legacy.modeCheck, "both import paths check the same mode buttons");
    Check(plugin.selectCaption == legacy.selectCaption, "both import paths caption the select button identically");
    Check(plugin.enabled == legacy.enabled, "both import paths enable the same controls");
    Check(plugin.boneListRows == legacy.boneListRows && plugin.boneListRows >= 1,
        "both import paths paint the model display-tree list");
    Check(plugin.modelComboSelection == plugin.modelComboCount - 1 &&
          plugin.mainComboSelection == static_cast<unsigned>(plugin.modelComboSelection),
        "the imported model is the selected row of combo 436");
    Check(legacy.modelComboSelection == legacy.modelComboCount - 1 &&
          legacy.mainComboSelection == static_cast<unsigned>(legacy.modelComboSelection),
        "the legacy import selects its model row the same way");
    Check(plugin.shadowCheck == legacy.shadowCheck,
        "both import paths leave the same shadow toggle state");
}

void Run(MMDApp* app, const wchar_t* modelPath) {
    Check(modelPath != nullptr && modelPath[0] != 0, "supply an imported PMX/PMD fixture");
    const HWND main = app->MainWindow();
    Check(main != nullptr && IsWindow(main), "drive the real hidden editor window");
    // The report is from the Simplified-Chinese UI; the mode caption and the
    // panel labels take language-specific paths.
    app->EnglishUI() = kUiChinese;

    Check(app->CameraMode() && app->ModelSlot(0) == nullptr,
        "start in the empty camera panel");
    app->state.followCameraEnabled = 0;

    ImportFromEditor(app, modelPath, "first-import");
    PanelState pluginPanel = CapturePanel(app);
    std::printf("IMPORT_PANEL state camera=%d optflag=%d,%d,%d,%d,%d,%d,%d edit=%s slot=%d combo=%d/%d interp=%d/%d listRows=%d\n",
        pluginPanel.camera, pluginPanel.optflag[0], pluginPanel.optflag[1], pluginPanel.optflag[2],
        pluginPanel.optflag[3], pluginPanel.optflag[4], pluginPanel.optflag[5], pluginPanel.optflag[6],
        ModeName(app->EditMode()), pluginPanel.selectedSlot,
        pluginPanel.modelComboSelection, pluginPanel.modelComboCount,
        pluginPanel.interpSelection, pluginPanel.interpCount, pluginPanel.boneListRows);
    Check(!pluginPanel.camera, "the first editor import enters the model panel");
    Check(pluginPanel.editMode == static_cast<int>(ViewportEditMode::Bone),
        "the first editor import leaves the select mode active");
    Check(pluginPanel.selectedSlot == 0 && app->SelectedModel() != nullptr,
        "the first editor import selects slot 0");
    Check(pluginPanel.modelComboCount == 2 && pluginPanel.modelComboSelection == 1,
        "combo 436 lists the camera row and the imported model, selected");
    Check(pluginPanel.interpCount == 6 && pluginPanel.interpSelection == 3,
        "combo 433 switches to the five bone channels plus the all entry");
    CheckModelPanelList(app, "after-import-list");
    Check(ModePanelMatches(app, "after-import"), "the imported model panel starts with consistent mode buttons");
    Check(SafeDriveFramesAndPaint(app, "after-import"),
        "frames and the first model-mode paint stay safe after the import");

    // The reported crash: click the select button after the import.
    CheckModeButtons(app);

    // Same import through the legacy LoadModelFile body, starting from the
    // camera panel again. Its published UI state is the reference for the
    // ordinary editor import.
    SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL, 0, 0);
    ApplyModelComboSelection(app);
    Check(app->CameraMode(), "switch back to the camera panel before the legacy import");
    LoadModelFile(app, modelPath, false);
    Check(!app->CameraMode() && app->SelectedModelSlot() == 1 && app->SelectedModel() != nullptr,
        "the legacy import enters the model panel and selects the new model");
    const PanelState legacyPanel = CapturePanel(app);
    std::printf("IMPORT_PANEL legacy camera=%d edit=%s slot=%d combo=%d/%d interp=%d/%d listRows=%d shadow=%d modelVisible=%d\n",
        legacyPanel.camera, ModeName(app->EditMode()), legacyPanel.selectedSlot,
        legacyPanel.modelComboSelection, legacyPanel.modelComboCount,
        legacyPanel.interpSelection, legacyPanel.interpCount, legacyPanel.boneListRows,
        legacyPanel.shadowCheck, legacyPanel.modelVisibleCheck);
    std::printf("IMPORT_PANEL plugin shadow=%d modelVisible=%d\n",
        pluginPanel.shadowCheck, pluginPanel.modelVisibleCheck);
    CheckPanelParity(pluginPanel, legacyPanel);

    // Import once more through the plugin path while the camera panel is
    // active, then click the mode buttons again: this is the user sequence in
    // the report, repeated after the panel already has models.
    SendMessageA(GetDlgItem(main, panel::kMainComboModel), CB_SETCURSEL, 0, 0);
    ApplyModelComboSelection(app);
    Check(app->CameraMode(), "switch to the camera panel before the second editor import");
    ImportFromEditor(app, modelPath, "second-import");
    Check(!app->CameraMode() && app->SelectedModelSlot() == 2 && app->SelectedModel() != nullptr,
        "a camera-panel editor import selects the newly imported model");
    CheckModelPanelList(app, "second-import-list");
    Check(SafeDriveFramesAndPaint(app, "after-second-import"),
        "frames and the model-mode paint stay safe after the second import");
    CheckModeButtons(app);
    Check(ModePanelMatches(app, "after-second-import"), "the second imported model panel stays consistent");

    // The reported crash class itself: the panel still reports model mode while
    // the selected slot no longer holds a model. The paint and frame paths read
    // the selected model directly once the panel says model mode, so the mode
    // command has to repair the panel instead of letting the next repaint fault.
    const auto modelSlot = app->SelectedModelSlot();
    app->SetSelectedModelSlot(static_cast<std::uint8_t>(kModelSlotCount - 1));
    Check(app->SelectedModel() == nullptr, "construct the stale model-panel selection");
    Check(ClickModeButton(app, panel::kBoneSelectRadio),
        "the select click repairs a stale model panel instead of faulting");
    Check(app->CameraMode(), "the stale model panel falls back to the camera panel");
    Check(app->EditMode() == ViewportEditMode::None, "the repaired panel has no edit mode");
    Check(SafeDriveFramesAndPaint(app, "stale-panel-repair"),
        "frames and the repaint stay safe after repairing the stale model panel");
    app->SetSelectedModelSlot(modelSlot);

    Check(!IsWindowVisible(main), "import panel probe stays hidden");
}
#endif

}  // namespace import_panel_checks
