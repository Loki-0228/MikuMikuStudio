#include "playback_timing_ui.hpp"
#include "physics_dialog_layout.hpp"
#include "physics_settings_controls.hpp"
#include "../physics/physics_engine_settings.hpp"
#include "../plugins/json.hpp"
#include "../plugins/physics_solver_registry.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/wave_audio_context.hpp"

#include <charconv>
#include <cmath>
#include <clocale>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace mikumikustudio::playback_timing_ui {
namespace {

constexpr UINT kPlaybackFps = 32922;
constexpr UINT kFollowDisplayCap = 32923;
constexpr UINT kInterpolate = 32924;
constexpr UINT kPhysicsSettings = 32925;

constexpr int kFps = 100;
constexpr int kResetPhysics = 107;
constexpr int kResetEngineParams = 108;
constexpr int kEngine = 3706;
constexpr int kHybridModel = 3707;
constexpr int kHybridSolver = 3708;

struct Text {
    const wchar_t* zh;
    const wchar_t* en;
    const wchar_t* ja;
};

const wchar_t* Tr(const MMDApp& app, Text text) {
    return app.EnglishUI() == kUiChinese ? text.zh
        : app.EnglishUI() == kUiEnglish ? text.en : text.ja;
}

constexpr Text kPlaybackTitle{L"播放帧率", L"Playback frame rate", L"再生フレームレート"};
constexpr Text kPhysicsTitle{L"物理运算设置", L"Physics settings", L"物理演算設定"};
constexpr Text kEngineOptionUnavailable{L"该选项在当前物理引擎中不可用。",
    L"That option is unavailable for this physics engine.", L"このオプションは現在の物理エンジンでは使用できません。"};
constexpr Text kEngineInvalidNumber{L"物理引擎设置含有无效或超出范围的数字。",
    L"A physics engine setting has an invalid or out-of-range number.", L"物理エンジン設定に無効または範囲外の数値があります。"};
constexpr Text kEngineApplyFailed{L"物理引擎拒绝了这些设置，之前的设置保持不变。",
    L"The physics engine rejected these settings; the previous settings remain unchanged.",
    L"物理エンジンがこれらの設定を拒否しました。以前の設定を維持します。"};
constexpr Text kEngineSaveFailed{L"无法写入本地配置文件，已还原之前的设置。",
    L"The settings could not be saved. The previous settings were restored.",
    L"設定を保存できなかったため、以前の設定に戻しました。"};
constexpr Text kEngineRestoreFailed{L"无法应用新设置。物理引擎也拒绝了之前的参数，请检查引擎状态。",
    L"The settings could not be applied. The engine also rejected the previous values. Check the engine status.",
    L"設定を適用できませんでした。以前の値も拒否されたため、エンジンの状態を確認してください。"};

bool SettingsAvailable(MMDApp& app) {
    return !app.PlaybackActive() && !app.RecordingWindow();
}

int Position(HMENU menu, UINT id) {
    const int count = GetMenuItemCount(menu);
    for (int pos = 0; pos < count; ++pos)
        if (GetMenuItemID(menu, pos) == id) return pos;
    return -1;
}

void SetItem(HMENU menu, UINT id, const wchar_t* text, bool enabled, bool checked = false) {
    ModifyMenuW(menu, id, MF_BYCOMMAND | MF_STRING |
        (enabled ? MF_ENABLED : MF_GRAYED) | (checked ? MF_CHECKED : MF_UNCHECKED), id, text);
}

void InsertSeparator(HMENU menu, int pos) {
    InsertMenuW(menu, pos, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
}

void InsertItem(HMENU menu, int pos, UINT id) {
    InsertMenuW(menu, pos, MF_BYPOSITION | MF_STRING, id, L"");
}

struct Dialog {
    struct EngineChoice {
        physics_backend::Engine builtin{};
        MmsHandle solver = 0;
    };
    struct EngineControl {
        const physics_engine_settings::Item* item = nullptr;
        HWND label = nullptr;
        HWND control = nullptr;
        HWND range = nullptr;
        int id = 0;
    };
    MMDApp& app;
    bool physics;
    physics_settings_controls::Editor controls;
    std::vector<EngineChoice> engines;
    physics_engine_settings::Schema engineSchema;
    HWND generalGroup = nullptr;
    HWND engineGroup = nullptr;
    std::vector<EngineControl> engineControls;
    physics_dialog_layout::ScrollState scroll;
    struct ModelEntry {
        int slot = -1;
        std::uint64_t identity = 0;
        std::uint64_t solver = physics_backend::kModelSolverFollowGlobal;
        std::wstring label;
    };
    struct HybridChoice {
        std::uint64_t solver = physics_backend::kModelSolverFollowGlobal;
        std::wstring label;
    };
    HWND hybridGroup = nullptr;
    HWND hybridModelLabel = nullptr;
    HWND hybridModelCombo = nullptr;
    HWND hybridSolverLabel = nullptr;
    HWND hybridSolverCombo = nullptr;
    std::vector<ModelEntry> hybridModels;
    std::vector<HybridChoice> hybridChoices;
};

void FillEngines(HWND window, Dialog& dialog) {
    const auto combo = GetDlgItem(window, kEngine);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    dialog.engines.clear();
    const auto add = [&](const wchar_t* name, Dialog::EngineChoice choice, bool selected) {
        const auto item = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        if (item < 0) return;
        dialog.engines.push_back(choice);
        if (selected) SendMessageW(combo, CB_SETCURSEL, item, 0);
    };
    const auto builtin = physics_backend::Selected();
    const auto active = build_profile::original ? MmsHandle{0} : physics_solver::Active();
    add(L"Bullet 2.75", {physics_backend::Engine::Bullet275},
        active == 0 && builtin == physics_backend::Engine::Bullet275);
    if (!build_profile::original) {
        for (const auto& solver : physics_solver::Choices())
            add(solver.name.c_str(), {builtin, solver.handle}, solver.handle == active);
    }
}

HWND Control(HWND dialog, const wchar_t* type, const wchar_t* text, DWORD style,
            int id, int x, int y, int width, int height, DWORD exStyle = 0) {
    RECT rect{x, y, x + width, y + height};
    MapDialogRect(dialog, &rect);
    const HWND control = CreateWindowExW(exStyle, type, text, WS_CHILD | WS_VISIBLE | style,
        rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
#if !MMD_ORIGINAL_PROFILE
    if (_wcsicmp(type, WC_COMBOBOXW) == 0) ui::GuardTrackbarSelector(control, true);
#endif
    SendMessageW(control, WM_SETFONT, SendMessageW(dialog, WM_GETFONT, 0, 0), FALSE);
    return control;
}

void Edit(HWND dialog, int id, const wchar_t* label, const wchar_t* value, int y, bool integer) {
    Control(dialog, L"STATIC", label, SS_LEFT, -1, 10, y + 2, 135, 12);
    Control(dialog, L"EDIT", value, WS_TABSTOP | ES_AUTOHSCROLL | (integer ? ES_NUMBER : 0),
            id, 149, y, 61, 14, WS_EX_CLIENTEDGE);
    SendDlgItemMessageW(dialog, id, EM_SETLIMITTEXT, 32, 0);
}

// ---- engine-specific physics settings (physics backend service 1.4) ------

std::wstring LabelText(const physics_engine_settings::Localized& text, int language) {
    return physics_engine_settings::Pick(text, language);
}

std::wstring NumberText(double value) {
    wchar_t text[64]{};
    swprintf(text, std::size(text), L"%.9g", value);
    return text;
}

plugins::Json NumberJson(std::string text) {
    plugins::Json value;
    value.kind = plugins::Json::Number;
    value.text = std::move(text);
    return value;
}

bool DrawEngineOption(const DRAWITEMSTRUCT& item) {
    if (item.CtlType != ODT_COMBOBOX || !item.hwndItem) return false;
    const bool available = SendMessageW(item.hwndItem, CB_GETITEMDATA,
        static_cast<WPARAM>(item.itemID), 0) != 0;
    wchar_t text[512]{};
    SendMessageW(item.hwndItem, CB_GETLBTEXT, static_cast<WPARAM>(item.itemID),
        reinterpret_cast<LPARAM>(text));
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    FillRect(item.hDC, &item.rcItem, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT
        : available ? COLOR_WINDOWTEXT : COLOR_GRAYTEXT));
    RECT rect = item.rcItem;
    rect.left += 4;
    DrawTextW(item.hDC, text, -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (item.itemState & ODS_FOCUS) DrawFocusRect(item.hDC, &item.rcItem);
    return true;
}

void ClearEngineControls(Dialog& dialog) {
    if (dialog.engineGroup) {
        DestroyWindow(dialog.engineGroup);
        dialog.engineGroup = nullptr;
    }
    for (const auto& control : dialog.engineControls) {
        if (control.label) DestroyWindow(control.label);
        if (control.control) DestroyWindow(control.control);
        if (control.range) DestroyWindow(control.range);
    }
    dialog.engineControls.clear();
    dialog.engineSchema = {};
}

constexpr int kPhysicsDialogWidth = 312;

void MovePhysicsButtons(HWND window, int dialogWidth, int y) {
    const auto move = [&](int id, int x, int w) {
        HWND control = GetDlgItem(window, id);
        if (!control) return;
        RECT rect{x, y, x + w, y + 15};
        MapDialogRect(window, &rect);
        MoveWindow(control, rect.left, rect.top, rect.right - rect.left,
            rect.bottom - rect.top, TRUE);
    };
    move(kResetPhysics, 8, 74);
    move(kResetEngineParams, 86, 82);
    move(IDOK, dialogWidth - 116, 51);
    move(IDCANCEL, dialogWidth - 59, 51);
}

void RebuildEngineControls(HWND window, Dialog& dialog, bool useSchemaDefaults = false) {
    physics_dialog_layout::ResetScroll(window, dialog.scroll);
    ClearEngineControls(dialog);
    const int index = static_cast<int>(SendDlgItemMessageW(window, kEngine, CB_GETCURSEL, 0, 0));
    constexpr int groupTop = 65;
    constexpr int rowStart = groupTop + 12;
    constexpr int rowPitch = 18;
    physics_dialog_layout::GridPlan plan{};
    plan.dialogWidthDlu = kPhysicsDialogWidth;
    if (index >= 0 && static_cast<std::size_t>(index) < dialog.engines.size()) {
        const auto solver = dialog.engines[static_cast<std::size_t>(index)].solver;
        if (solver) {
            const auto schemaJson = physics_solver::EngineSettingsSchemaJson(solver);
            std::string parseError;
            if (!schemaJson.empty() &&
                physics_engine_settings::ParseSchema(schemaJson, dialog.engineSchema, parseError)) {
                const auto engine = physics_solver::EngineNameUtf8(solver);
                const auto persisted = (useSchemaDefaults || engine.empty()) ? std::string()
                    : physics_engine_settings::LoadPersisted(engine);
                plugins::Json values;
                bool repaired = false;
                physics_engine_settings::ParseValues(dialog.engineSchema, persisted, values, repaired);
                const int language = dialog.app.EnglishUI();
                std::size_t visibleCount = 0;
                for (const auto& item : dialog.engineSchema.items) {
                    if (values.object.find(item.id) != values.object.end()) ++visibleCount;
                }
                if (visibleCount > 0) {
                    const int fixedVertical = build_profile::original ? (groupTop + 30) : (groupTop + 62);
                    plan = physics_dialog_layout::ComputeEngineGrid(
                        window, kPhysicsDialogWidth, fixedVertical, static_cast<int>(visibleCount),
                        288, 12, rowPitch);
                    std::wstring groupTitle = Tr(dialog.app,
                        {L"引擎参数", L"Engine settings", L"エンジン設定"});
                    if (!engine.empty()) {
                        groupTitle += L" — ";
                        groupTitle += plugins::Wide(engine);
                    }
                    dialog.engineGroup = Control(window, L"BUTTON", groupTitle.c_str(),
                        BS_GROUPBOX, -1, 8, groupTop, plan.dialogWidthDlu - 16, plan.groupHeightDlu);
                }
                int visibleIdx = 0;
                for (std::size_t i = 0; i < dialog.engineSchema.items.size(); ++i) {
                    const auto& item = dialog.engineSchema.items[i];
                    const auto found = values.object.find(item.id);
                    if (found == values.object.end()) continue;
                    const auto& value = found->second;
                    Dialog::EngineControl control;
                    control.item = &item;
                    control.id = kEngineSettingsControlBase + static_cast<int>(i);
                    const int col = plan.rowsPerCol > 0 ? (visibleIdx / plan.rowsPerCol) : 0;
                    const int row = plan.rowsPerCol > 0 ? (visibleIdx % plan.rowsPerCol) : visibleIdx;
                    const int colX = 16 + col * (plan.colWidthDlu + plan.colGapDlu);
                    const int y = rowStart + row * rowPitch;
                    const auto label = LabelText(item.label, language);
                    control.label = Control(window, L"STATIC", label.c_str(), SS_LEFT | SS_ENDELLIPSIS, -1,
                        colX, y + 2, 112, 12);
                    std::wstring rangeText;
                    if ((item.kind == physics_engine_settings::Kind::Int ||
                         item.kind == physics_engine_settings::Kind::Float) &&
                        (item.hasMinimum || item.hasMaximum)) {
                        if (item.hasMinimum) rangeText += NumberText(item.minimum);
                        rangeText += L"\u2013";
                        if (item.hasMaximum) rangeText += NumberText(item.maximum);
                    }
                    switch (item.kind) {
                    case physics_engine_settings::Kind::Enum: {
                        control.control = Control(window, L"COMBOBOX", L"",
                            WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                            control.id, colX + 114, y, 166, 110);
                        int selection = 0;
                        for (std::size_t option = 0; option < item.options.size(); ++option) {
                            const auto optionText = LabelText(item.options[option].label, language);
                            const auto added = SendMessageW(control.control, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(optionText.c_str()));
                            if (added < 0) continue;
                            SendMessageW(control.control, CB_SETITEMDATA, added,
                                item.options[option].available ? 1 : 0);
                            if (item.options[option].value == value.text)
                                selection = static_cast<int>(added);
                        }
                        SendMessageW(control.control, CB_SETCURSEL, selection, 0);
                        break;
                    }
                    case physics_engine_settings::Kind::Int: {
                        const auto initial = plugins::Wide(value.text);
                        control.control = Control(window, L"EDIT", initial.c_str(),
                            WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, control.id, colX + 114, y, 64, 14,
                            WS_EX_CLIENTEDGE);
                        SendDlgItemMessageW(window, control.id, EM_SETLIMITTEXT, 16, 0);
                        if (!rangeText.empty()) {
                            control.range = Control(window, L"STATIC", rangeText.c_str(),
                                SS_LEFT, -1, colX + 182, y + 2, 98, 12);
                        }
                        break;
                    }
                    case physics_engine_settings::Kind::Float: {
                        const auto initial = plugins::Wide(value.text);
                        control.control = Control(window, L"EDIT", initial.c_str(),
                            WS_TABSTOP | ES_AUTOHSCROLL, control.id, colX + 114, y, 64, 14,
                            WS_EX_CLIENTEDGE);
                        SendDlgItemMessageW(window, control.id, EM_SETLIMITTEXT, 32, 0);
                        if (!rangeText.empty()) {
                            control.range = Control(window, L"STATIC", rangeText.c_str(),
                                SS_LEFT, -1, colX + 182, y + 2, 98, 12);
                        }
                        break;
                    }
                    case physics_engine_settings::Kind::Bool:
                        control.control = Control(window, L"BUTTON", L"",
                            WS_TABSTOP | BS_AUTOCHECKBOX, control.id, colX + 114, y, 20, 14);
                        SendMessageW(control.control, BM_SETCHECK,
                            value.text == "true" ? BST_CHECKED : BST_UNCHECKED, 0);
                        break;
                    }
                    dialog.engineControls.push_back(control);
                    ++visibleIdx;
                }
            }
        }
    }
    if (dialog.generalGroup) {
        RECT g{8, 6, plan.dialogWidthDlu - 8, 60};
        MapDialogRect(window, &g);
        MoveWindow(dialog.generalGroup, g.left, g.top, g.right - g.left, g.bottom - g.top, TRUE);
    }
    const int hybridTop = plan.groupHeightDlu > 0 ? (groupTop + plan.groupHeightDlu + 6) : 65;
    int buttons = hybridTop + 2;
    if (!build_profile::original) {
        if (dialog.hybridGroup) { DestroyWindow(dialog.hybridGroup); dialog.hybridGroup = nullptr; }
        if (dialog.hybridModelLabel) { DestroyWindow(dialog.hybridModelLabel); dialog.hybridModelLabel = nullptr; }
        if (dialog.hybridModelCombo) { DestroyWindow(dialog.hybridModelCombo); dialog.hybridModelCombo = nullptr; }
        if (dialog.hybridSolverLabel) { DestroyWindow(dialog.hybridSolverLabel); dialog.hybridSolverLabel = nullptr; }
        if (dialog.hybridSolverCombo) { DestroyWindow(dialog.hybridSolverCombo); dialog.hybridSolverCombo = nullptr; }
        const bool wideHybrid = plan.columns >= 2;
        const int hybridHeight = wideHybrid ? 31 : 49;
        dialog.hybridGroup = Control(window, L"BUTTON",
            Tr(dialog.app, {L"按模型分配引擎（混合后端）", L"Per-model physics (hybrid)", L"モデル別物理エンジン（ハイブリッド）"}),
            BS_GROUPBOX, -1, 8, hybridTop, plan.dialogWidthDlu - 16, hybridHeight);
        if (wideHybrid) {
            const int col2X = 16 + plan.colWidthDlu + plan.colGapDlu;
            dialog.hybridModelLabel = Control(window, L"STATIC",
                Tr(dialog.app, {L"模型", L"Model", L"モデル"}), SS_LEFT, -1, 16, hybridTop + 14, 112, 12);
            dialog.hybridModelCombo = Control(window, L"COMBOBOX", L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kHybridModel, 130, hybridTop + 12, 166, 100);
            dialog.hybridSolverLabel = Control(window, L"STATIC",
                Tr(dialog.app, {L"该模型引擎", L"Model engine", L"割当エンジン"}), SS_LEFT, -1, col2X, hybridTop + 14, 112, 12);
            dialog.hybridSolverCombo = Control(window, L"COMBOBOX", L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kHybridSolver, col2X + 114, hybridTop + 12, 166, 100);
        } else {
            dialog.hybridModelLabel = Control(window, L"STATIC",
                Tr(dialog.app, {L"模型", L"Model", L"モデル"}), SS_LEFT, -1, 16, hybridTop + 14, 112, 12);
            dialog.hybridModelCombo = Control(window, L"COMBOBOX", L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kHybridModel, 130, hybridTop + 12, 166, 100);
            dialog.hybridSolverLabel = Control(window, L"STATIC",
                Tr(dialog.app, {L"该模型引擎", L"Model engine", L"割当エンジン"}), SS_LEFT, -1, 16, hybridTop + 32, 112, 12);
            dialog.hybridSolverCombo = Control(window, L"COMBOBOX", L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kHybridSolver, 130, hybridTop + 30, 166, 100);
        }

        for (const auto& m : dialog.hybridModels)
            SendMessageW(dialog.hybridModelCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(m.label.c_str()));
        for (const auto& c : dialog.hybridChoices)
            SendMessageW(dialog.hybridSolverCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(c.label.c_str()));
        if (dialog.hybridModels.empty()) {
            SendMessageW(dialog.hybridModelCombo, CB_ADDSTRING, 0,
                reinterpret_cast<LPARAM>(Tr(dialog.app, {L"（未加载模型）", L"(No models loaded)", L"(モデル未読込)"})));
            SendMessageW(dialog.hybridModelCombo, CB_SETCURSEL, 0, 0);
            SendMessageW(dialog.hybridSolverCombo, CB_SETCURSEL, 0, 0);
            EnableWindow(dialog.hybridModelCombo, FALSE);
            EnableWindow(dialog.hybridSolverCombo, FALSE);
        } else {
            SendMessageW(dialog.hybridModelCombo, CB_SETCURSEL, 0, 0);
            const auto assigned = dialog.hybridModels.front().solver;
            int sel = 0;
            for (std::size_t ci = 0; ci < dialog.hybridChoices.size(); ++ci) {
                if (dialog.hybridChoices[ci].solver == assigned) { sel = static_cast<int>(ci); break; }
            }
            SendMessageW(dialog.hybridSolverCombo, CB_SETCURSEL, sel, 0);
        }
        buttons = hybridTop + hybridHeight + 7;
    }
    MovePhysicsButtons(window, plan.dialogWidthDlu, buttons);
    if (HWND resetEngineBtn = GetDlgItem(window, kResetEngineParams)) {
        EnableWindow(resetEngineBtn, dialog.engineControls.empty() ? FALSE : TRUE);
    }
    physics_dialog_layout::ResizeAndClampDialog(window, plan.dialogWidthDlu, buttons + 23, dialog.scroll);
}

bool ReadEngineValues(HWND window, Dialog& dialog, std::string& valuesJson,
                      std::wstring& error) {
    plugins::Json values;
    values.kind = plugins::Json::Object;
    for (const auto& control : dialog.engineControls) {
        const auto& item = *control.item;
        plugins::Json parsed;
        switch (item.kind) {
        case physics_engine_settings::Kind::Enum: {
            const int selected = static_cast<int>(SendDlgItemMessageW(window, control.id,
                CB_GETCURSEL, 0, 0));
            if (selected < 0 || static_cast<std::size_t>(selected) >= item.options.size() ||
                SendDlgItemMessageW(window, control.id, CB_GETITEMDATA, selected, 0) == 0) {
                error = Tr(dialog.app, kEngineOptionUnavailable);
                return false;
            }
            parsed.kind = plugins::Json::StringValue;
            parsed.text = item.options[static_cast<std::size_t>(selected)].value;
            break;
        }
        case physics_engine_settings::Kind::Int: {
            char text[34]{};
            GetDlgItemTextA(window, control.id, text, static_cast<int>(std::size(text)));
            int value = 0;
            if (!frame_limits::Parse(text, value) ||
                (item.hasMinimum && double(value) < item.minimum) ||
                (item.hasMaximum && double(value) > item.maximum)) {
                error = Tr(dialog.app, kEngineInvalidNumber);
                return false;
            }
            parsed = NumberJson(std::to_string(value));
            break;
        }
        case physics_engine_settings::Kind::Float: {
            wchar_t text[64]{};
            GetDlgItemTextW(window, control.id, text, static_cast<int>(std::size(text)));
            const auto locale = _create_locale(LC_NUMERIC, "C");
            if (!locale) {
                error = Tr(dialog.app, kEngineInvalidNumber);
                return false;
            }
            wchar_t* end = nullptr;
            const double value = _wcstod_l(text, &end, locale);
            _free_locale(locale);
            if (end == text || *end != 0 || !std::isfinite(value) ||
                (item.hasMinimum && value < item.minimum) ||
                (item.hasMaximum && value > item.maximum)) {
                error = Tr(dialog.app, kEngineInvalidNumber);
                return false;
            }
            char buffer[64];
            const auto formatted = std::to_chars(buffer, buffer + sizeof buffer, value);
            if (formatted.ec != std::errc()) {
                error = Tr(dialog.app, kEngineInvalidNumber);
                return false;
            }
            parsed = NumberJson(std::string(buffer, formatted.ptr));
            break;
        }
        case physics_engine_settings::Kind::Bool:
            parsed.kind = plugins::Json::Boolean;
            parsed.text = SendDlgItemMessageW(window, control.id, BM_GETCHECK, 0, 0) == BST_CHECKED
                ? "true" : "false";
            break;
        }
        values.object.emplace(item.id, std::move(parsed));
    }
    valuesJson = physics_engine_settings::SerializeValues(values);
    if (valuesJson.empty()) {
        error = Tr(dialog.app, kEngineInvalidNumber);
        return false;
    }
    return true;
}

bool ReadInteger(HWND dialog, int id, int minimum, int maximum, int& value) {
    char text[34]{};
    GetDlgItemTextA(dialog, id, text, static_cast<int>(std::size(text)));
    return frame_limits::Parse(text, value) && value >= minimum && value <= maximum;
}

bool Reject(HWND window, Dialog& dialog, int id, Text message) {
    MessageBoxW(window, Tr(dialog.app, message),
        Tr(dialog.app, dialog.physics ? kPhysicsTitle : kPlaybackTitle), MB_OK | MB_ICONWARNING);
    SetFocus(GetDlgItem(window, id));
    SendDlgItemMessageW(window, id, EM_SETSEL, 0, -1);
    return false;
}

bool Apply(HWND window, Dialog& dialog) {
    auto& settings = dialog.app.PlaybackTiming();
    if (!SettingsAvailable(dialog.app)) return false;
    auto proposed = settings;
    if (!dialog.physics) {
        if (!ReadInteger(window, kFps, 1, 240, proposed.playbackFps) || !playback_timing::Valid(proposed))
            return Reject(window, dialog, kFps,
                {L"请输入 1 到 240 之间的整数帧率。", L"Enter a whole frame rate from 1 to 240.",
                 L"1～240 の整数を入力してください。"});
        settings.playbackFps = proposed.playbackFps;
        return true;
    }

    std::wstring error;
    if (!dialog.controls.Read(proposed.physics,error)) {
        MessageBoxW(window,error.c_str(),Tr(dialog.app,kPhysicsTitle),MB_OK|MB_ICONWARNING);
        return false;
    }
    proposed.followPlaybackFps = false;
    if (!playback_timing::Valid(proposed)) return false;
    const auto selected = SendDlgItemMessageW(window,kEngine,CB_GETCURSEL,0,0);
    if (selected < 0 || static_cast<std::size_t>(selected) >= dialog.engines.size()) return false;
    const auto engine = dialog.engines[selected];
    if (physics_solver::Busy()) return false;
    if (engine.solver) {
        if (!physics_solver::IsRegistered(engine.solver)) {
            FillEngines(window, dialog);
            MessageBoxW(window, Tr(dialog.app, {L"该物理引擎已卸载，请重新选择。",
                L"The physics engine was unloaded. Choose another engine.", L"物理エンジンがアンロードされました。選び直してください。"}),
                Tr(dialog.app, kPhysicsTitle), MB_OK | MB_ICONWARNING);
            SetFocus(GetDlgItem(window, kEngine));
            return false;
        }
        std::string valuesJson;
        std::wstring engineError;
        if (!ReadEngineValues(window, dialog, valuesJson, engineError)) {
            MessageBoxW(window, engineError.c_str(), Tr(dialog.app, kPhysicsTitle),
                MB_OK | MB_ICONWARNING);
            return false;
        }
        if (physics_solver::HasEngineSettings(engine.solver)) {
            const auto previous = physics_solver::AppliedEngineSettings(engine.solver);
            const auto name = physics_solver::EngineNameUtf8(engine.solver);
            const auto applied = physics_solver::ApplyEngineSettings(engine.solver,
                dialog.engineControls.empty() ? std::string_view{} : std::string_view(valuesJson));
            if (applied != MMS_OK || (!name.empty() && !physics_engine_settings::SavePersisted(name, valuesJson))) {
                const auto restored = physics_solver::ApplyEngineSettings(engine.solver, previous);
                const auto message = restored != MMS_OK ? kEngineRestoreFailed :
                    (applied != MMS_OK ? kEngineApplyFailed : kEngineSaveFailed);
                MessageBoxW(window, Tr(dialog.app, message),
                    Tr(dialog.app, kPhysicsTitle), MB_OK | MB_ICONWARNING);
                return false;
            }
        }
        // Selection retires the old solver's worlds, so it is the last step.
        if (physics_solver::SelectFromHost(engine.solver) != MMS_OK) return false;
    } else {
        physics_backend::Select(engine.builtin);
    }
    if (!build_profile::original) {
        for (const auto& m : dialog.hybridModels) {
            const auto* raw = dialog.app.ModelSlot(m.slot);
            if (raw && mdl::KeyPoolIdentity(mdl::Mdl(raw)->displayKeys) == m.identity)
                physics_backend::SetModelSolver(m.identity, m.solver);
        }
    }
    settings = std::move(proposed);
    return true;
}

void Init(HWND window, Dialog& dialog) {
    auto& app = dialog.app;
    const auto& settings = app.PlaybackTiming();
    SetWindowTextW(window, Tr(app, dialog.physics ? kPhysicsTitle : kPlaybackTitle));
    if (dialog.physics) {
        auto physical = settings.physics;
        physical.baseRateHz = playback_timing::PhysicsRate(settings);
        physical.substeps = physical.rateMultiplier = 1;
        dialog.generalGroup = Control(window, L"BUTTON", Tr(app, {L"基础设置", L"General", L"基本設定"}),
                BS_GROUPBOX, -1, 8, 6, kPhysicsDialogWidth - 16, 54);
        Control(window, L"STATIC", Tr(app, {L"物理引擎", L"Physics engine", L"物理エンジン"}),
                SS_LEFT, -1, 16, 20, 112, 12);
        Control(window, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                kEngine, 130, 18, 166, 100);
        FillEngines(window, dialog);
        if (!build_profile::original) {
            dialog.hybridModels.clear();
            for (int slot = 0; slot < kModelSlotCount; ++slot) {
                if (auto* model = app.ModelSlot(slot)) {
                    const auto identity = mdl::KeyPoolIdentity(mdl::Mdl(model)->displayKeys);
                    if (!identity) continue;
                    const wchar_t* jp = mdl::PmxTextBuffer(model, mdl::PmxTextBufferSlot::japaneseName);
                    const wchar_t* en = mdl::PmxTextBuffer(model, mdl::PmxTextBufferSlot::englishName);
                    std::wstring name = (app.EnglishUI() == kUiEnglish && en && *en) ? en : (jp && *jp ? jp : L"");
                    if (name.empty()) name = L"Model " + std::to_wstring(slot + 1);
                    dialog.hybridModels.push_back({slot, identity, physics_backend::GetModelSolver(identity),
                                                   L"[" + std::to_wstring(slot + 1) + L"] " + name});
                }
            }
            dialog.hybridChoices.clear();
            dialog.hybridChoices.push_back({physics_backend::kModelSolverFollowGlobal,
                Tr(app, {L"跟随全局", L"Follow global", L"全体設定に従う"})});
            dialog.hybridChoices.push_back({physics_backend::kModelSolverBuiltin,
                Tr(app, {L"内置 Bullet 2.75", L"Built-in Bullet 2.75", L"標準 Bullet 2.75"})});
            for (const auto& solver : physics_solver::Choices()) {
                if (physics_solver::OfflineBakeOnly(solver.handle)) continue;
                dialog.hybridChoices.push_back({static_cast<std::uint64_t>(solver.handle), solver.name});
            }
        }
        dialog.controls.Create(window, app.EnglishUI(), 16, 37, 280, physical, true);
    } else {
        Edit(window, kFps, Tr(app, {L"播放帧率（FPS）", L"Playback frame rate (FPS)", L"再生フレームレート（FPS）"}),
             std::to_wstring(settings.playbackFps).c_str(), 10, true);
    }
    const int buttonY = dialog.physics ? 67 : 33;
    if (dialog.physics) {
        Control(window, L"BUTTON", Tr(app, {L"恢复默认", L"Restore defaults", L"既定値に戻す"}),
                WS_TABSTOP | BS_PUSHBUTTON, kResetPhysics, 8, buttonY, 74, 15);
        Control(window, L"BUTTON", Tr(app, {L"重置引擎参数", L"Reset engine", L"エンジン初期化"}),
                WS_TABSTOP | BS_PUSHBUTTON, kResetEngineParams, 86, buttonY, 82, 15);
    }
    Control(window, L"BUTTON", Tr(app, {L"确定", L"OK", L"OK"}),
            WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, dialog.physics ? 196 : 102, buttonY, dialog.physics ? 51 : 50, 15);
    Control(window, L"BUTTON", Tr(app, {L"取消", L"Cancel", L"キャンセル"}),
            WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, dialog.physics ? 253 : 160, buttonY, dialog.physics ? 51 : 50, 15);
    SendMessageW(window, DM_SETDEFID, IDOK, 0);
    if (dialog.physics) RebuildEngineControls(window, dialog);
}

INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lParam);
        Init(window, *reinterpret_cast<Dialog*>(lParam));
        return TRUE;
    }
    auto* dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!dialog) return FALSE;
    if (dialog->physics && physics_dialog_layout::HandleDialogScroll(window, message, wParam, lParam, dialog->scroll))
        return TRUE;
    if (dialog->physics && message == WM_DRAWITEM && lParam) {
        const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item.CtlType == ODT_COMBOBOX) return DrawEngineOption(item) ? TRUE : FALSE;
    }
    if (dialog->physics && dialog->controls.Handle(message,wParam,lParam)) return TRUE;
    if (message != WM_COMMAND) return FALSE;
    switch (LOWORD(wParam)) {
    case IDOK:
        if (Apply(window, *dialog)) EndDialog(window, IDOK);
        return TRUE;
    case IDCANCEL:
        EndDialog(window, IDCANCEL);
        return TRUE;
    case kResetPhysics:
        if (!dialog->physics || HIWORD(wParam) != BN_CLICKED) return FALSE;
        dialog->controls.Set(bake::Settings{});
        SendDlgItemMessageW(window,kEngine,CB_SETCURSEL,0,0);
        for (auto& model : dialog->hybridModels)
            model.solver = physics_backend::kModelSolverFollowGlobal;
        RebuildEngineControls(window, *dialog, true);
        return TRUE;
    case kResetEngineParams:
        if (!dialog->physics || HIWORD(wParam) != BN_CLICKED) return FALSE;
        RebuildEngineControls(window, *dialog, true);
        return TRUE;
    case kEngine:
        if (!dialog->physics || HIWORD(wParam) != CBN_SELCHANGE) return FALSE;
        RebuildEngineControls(window, *dialog);
        return TRUE;
    case kHybridModel:
        if (!dialog->physics || HIWORD(wParam) != CBN_SELCHANGE) return FALSE;
        if (!dialog->hybridModels.empty() && dialog->hybridModelCombo && dialog->hybridSolverCombo) {
            const int mIdx = static_cast<int>(SendMessageW(dialog->hybridModelCombo, CB_GETCURSEL, 0, 0));
            if (mIdx >= 0 && static_cast<std::size_t>(mIdx) < dialog->hybridModels.size()) {
                const auto assigned = dialog->hybridModels[static_cast<std::size_t>(mIdx)].solver;
                int sel = 0;
                for (std::size_t ci = 0; ci < dialog->hybridChoices.size(); ++ci) {
                    if (dialog->hybridChoices[ci].solver == assigned) { sel = static_cast<int>(ci); break; }
                }
                SendMessageW(dialog->hybridSolverCombo, CB_SETCURSEL, sel, 0);
            }
        }
        return TRUE;
    case kHybridSolver:
        if (!dialog->physics || HIWORD(wParam) != CBN_SELCHANGE) return FALSE;
        if (!dialog->hybridModels.empty() && dialog->hybridModelCombo && dialog->hybridSolverCombo) {
            const int mIdx = static_cast<int>(SendMessageW(dialog->hybridModelCombo, CB_GETCURSEL, 0, 0));
            const int cIdx = static_cast<int>(SendMessageW(dialog->hybridSolverCombo, CB_GETCURSEL, 0, 0));
            if (mIdx >= 0 && static_cast<std::size_t>(mIdx) < dialog->hybridModels.size() &&
                cIdx >= 0 && static_cast<std::size_t>(cIdx) < dialog->hybridChoices.size()) {
                dialog->hybridModels[static_cast<std::size_t>(mIdx)].solver =
                    dialog->hybridChoices[static_cast<std::size_t>(cIdx)].solver;
            }
        }
        return TRUE;
    default:
        return FALSE;
    }
}

void ShowDialog(MMDApp& app, bool physics) {
    Dialog dialog{app, physics};
    const int previousFps = app.PlaybackTiming().playbackFps;
    DLGTEMPLATE layout{};
    layout.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER;
    layout.cx = physics ? kPhysicsDialogWidth : 220;
    layout.cy = physics ? 114 : 58;
    std::vector<WORD> data((sizeof(layout) + 1) / 2);
    std::memcpy(data.data(), &layout, sizeof(layout));
    data.insert(data.end(), {0, 0, 0, 9});
    constexpr wchar_t font[] = L"Segoe UI";
    data.insert(data.end(), std::begin(font), std::end(font));
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), reinterpret_cast<const DLGTEMPLATE*>(data.data()),
                           app.MainWindow(), DialogProc, reinterpret_cast<LPARAM>(&dialog));
    if (app.PlaybackTiming().playbackFps != previousFps) {
        if (app.Renderer() && app.PanelDC()) PanelPaint(&app);
        if (app.WaveEnabled() && app.Audio() && app.Audio()->timelineDC) {
            TimelineDrawTicks(app.TimelineStartFrame(), app.SidebarWidth());
            const RECT strip = TimelineRulerDamage(&app);
            InvalidateRect(app.MainWindow(), &strip, FALSE);
        }
    }
}

}  // namespace

void RefreshMenu(MMDApp* app) {
    if (!app || !app->MainWindow()) return;
    const HMENU bar = GetMenu(app->MainWindow());
    if (!bar) return;
    const auto& settings = app->PlaybackTiming();
    const bool enabled = SettingsAvailable(*app);

    const HMENU view = GetSubMenu(bar, 2);
    if (view) {
        const int capEnd = Position(view, 236);
        const int cpuPower = Position(view, 299);
        if (capEnd >= 0 && cpuPower > capEnd && Position(view, kPlaybackFps) < 0) {
            InsertItem(view, capEnd + 1, kFollowDisplayCap);
            const int pos = cpuPower + 1;
            InsertItem(view, pos, kPlaybackFps);
            InsertSeparator(view, pos + 1);
            InsertItem(view, pos + 2, kInterpolate);
            InsertSeparator(view, pos + 3);
        }
        SetItem(view, kFollowDisplayCap,
            Tr(*app, {L"采用播放帧率作为上限", L"Use playback frame rate as limit", L"再生フレームレートを上限にする"}),
            enabled, settings.displayFollowsPlaybackFps);
        SetItem(view, kPlaybackFps,
            Tr(*app, {L"播放帧率…", L"Playback frame rate…", L"再生フレームレート…"}), enabled);
        SetItem(view, kInterpolate,
            Tr(*app, {L"连续帧超帧率优化", L"Smooth playback above timeline FPS", L"再生フレーム間を補間する"}),
            enabled, settings.interpolate);
        for (const auto& [id, limit] : {std::pair{234u, 1000.f}, {235u, 30.f}, {236u, 60.f}})
            CheckMenuItem(view, id, MF_BYCOMMAND |
                (!settings.displayFollowsPlaybackFps && app->state.fpsLimit == limit ? MF_CHECKED : MF_UNCHECKED));
    }

    const HMENU physics = GetSubMenu(bar, 5);
    if (physics) {
        const int reset = Position(physics, 268);
        if (reset >= 0 && Position(physics, kPhysicsSettings) < 0)
            InsertItem(physics, reset + 1, kPhysicsSettings);
        SetItem(physics, kPhysicsSettings,
            Tr(*app, {L"物理运算设置…", L"Physics settings…", L"物理演算設定…"}), enabled);
    }
}

bool HandleCommand(MMDApp* app, unsigned command) {
    if (!app || command < kPlaybackFps || command > kPhysicsSettings) return false;
    auto& settings = app->PlaybackTiming();
    if (SettingsAvailable(*app)) {
        if (command == kFollowDisplayCap) settings.displayFollowsPlaybackFps = true;
        else if (command == kInterpolate) settings.interpolate = !settings.interpolate;
        else ShowDialog(*app, command == kPhysicsSettings);
    }
    RefreshMenu(app);
    return true;
}
}
