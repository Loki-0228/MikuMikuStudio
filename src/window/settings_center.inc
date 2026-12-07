#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <string>
#include <vector>
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "mikumikustudio/skinning_menu.hpp"
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/frame_presentation.hpp"

namespace mikumikustudio::system_settings_ui {
#if !MMD_ORIGINAL_PROFILE
namespace {
enum Page { General, Viewport, Rendering, Keyboard, Backup, PageCount };
constexpr int navId = 601, headerTitleId = 602, headerDescId = 603, footerHintId = 606,
    firstButton = 620, catalogList = 60012;
constexpr UINT guideOpacity = 60001, keysEdit = 60002, keysImport = 60003,
    keysExport = 60004, settingsImport = 60005, settingsExport = 60006, legIkPole = 60007, outlineHull = 60008;

struct Caption { const wchar_t* zh; const wchar_t* en; const wchar_t* ja; };
const wchar_t* Local(MMDApp* app, Caption text) {
    return app->EnglishUI() == 2 ? text.zh : app->EnglishUI() ? text.en : text.ja;
}
constexpr Caption pages[] = {
    {L"常规与界面", L"General & Interface", L"一般と表示"},
    {L"视口与编辑", L"Viewport & Editing", L"ビューと編集"},
    {L"渲染与设备", L"Rendering & Devices", L"描画とデバイス"},
    {L"快捷键", L"Keyboard Shortcuts", L"ショートカット"},
    {L"备份与配置", L"Backup & Config", L"バックアップと設定"}
};
constexpr Caption pageDescriptions[] = {
    {L"界面语言、模型翻译、窗口行为与界面缩放。",
     L"UI language, model translation, window behavior and interface scale.",
     L"表示言語、モデル翻訳、ウィンドウ動作と表示倍率。"},
    {L"视口操作柄、辅助线显示以及骨骼与姿态编辑选项。",
     L"Viewport gizmos, axis guides, and bone/pose editing controls.",
     L"ビューポート操作ハンドル、補助線、ボーン編集設定。"},
    {L"渲染运算设备、抗锯齿组件与模型轮廓线效果。",
     L"Rendering processors, antialiasing modules and model outline hull.",
     L"描画デバイス、アンチエイリアス、モデルの輪郭線設定。"},
    {L"查看完整快捷键映射，修改可重绑动作或导入导出配置。",
     L"Browse editable and fixed shortcuts, rebind actions, or import/export.",
     L"ショートカット一覧の確認、変更、読み込みと書き出し。"},
    {L"撤销历史与资源预算、自动备份策略以及全局配置文件迁移。",
     L"Undo history, resource budgets, automatic backups and full settings transfer.",
     L"履歴・リソース上限、自動バックアップ、設定ファイルの移行。"}
};
constexpr Caption title{L"设置", L"Settings", L"設定"};
constexpr Caption outlineTitle{L"模型轮廓线", L"Model outlines", L"モデルの輪郭線"};

// Remember the last active settings page across close/reopen in this session.
int lastCenterPage = General;

struct OutlineHullDialog {
    MMDApp* app;
    antialias::OutlineHull initialHull;
    unsigned initialPercent;
    bool syncing = false;
};

void RefreshPreviewWindow(MMDApp* app) {
    if (!app) return;
    if (HWND main = app->MainWindow()) InvalidateRect(main, &app->ViewportRect(), FALSE);
    if (HWND floating = app->FloatingWindow()) InvalidateRect(floating, nullptr, FALSE);
    PresentViewportPreview(app);
}

void PreviewOutlineFromDialog(HWND dialog, const OutlineHullDialog& state) {
    const bool silhouette = IsDlgButtonChecked(dialog, 102) == BST_CHECKED;
    const auto mode = silhouette ? antialias::OutlineHull::Silhouette : antialias::OutlineHull::Classic;
    const unsigned percent = silhouette
        ? static_cast<unsigned>(std::clamp<LRESULT>(SendDlgItemMessageW(dialog, 105, TBM_GETPOS, 0, 0), 0, 100))
        : state.initialPercent;
    antialias::PreviewOutlineHull(state.app, mode, percent);
    RefreshPreviewWindow(state.app);
}

INT_PTR CALLBACK OutlineHullProcedure(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<OutlineHullDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<OutlineHullDialog*>(lp);
        SetWindowLongPtrW(dialog, DWLP_USER, lp);
        auto* app = state->app;
        SetWindowTextW(dialog, Local(app, outlineTitle));
        SetDlgItemTextW(dialog, 101, Local(app, {L"经典 MMD（Inverted Hull）", L"Classic MMD (Inverted Hull)", L"MMD 標準（Inverted Hull）"}));
        SetDlgItemTextW(dialog, 102, Local(app, {L"轮廓线溢出控制", L"Outline overflow control", L"輪郭線のはみ出し抑制"}));
        SetDlgItemTextW(dialog, 103, Local(app, {L"视线后推（挤出距离的 0–100%）", L"Push-back (% of extrusion, 0–100)", L"視線方向の押し込み（押出量の 0–100%）"}));
        SetDlgItemTextW(dialog, IDOK, Local(app, {L"确定", L"OK", L"決定"}));
        SetDlgItemTextW(dialog, IDCANCEL, Local(app, {L"取消", L"Cancel", L"キャンセル"}));
        CheckRadioButton(dialog, 101, 102, state->initialHull == antialias::OutlineHull::Silhouette ? 102 : 101);
        SendDlgItemMessageW(dialog, 105, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendDlgItemMessageW(dialog, 105, TBM_SETPAGESIZE, 0, 5);
        SendDlgItemMessageW(dialog, 105, TBM_SETPOS, TRUE, state->initialPercent);
        state->syncing = true;
        SendDlgItemMessageW(dialog, 104, EM_SETLIMITTEXT, 3, 0);
        SetDlgItemInt(dialog, 104, state->initialPercent, FALSE);
        state->syncing = false;
        const bool silhouette = state->initialHull == antialias::OutlineHull::Silhouette;
        for (int id : {103, 104, 105, 106}) EnableWindow(GetDlgItem(dialog, id), silhouette);
        return TRUE;
    }
    if (!state || !state->app) return FALSE;
    auto* app = state->app;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        antialias::PreviewOutlineHull(app, state->initialHull, state->initialPercent);
        RefreshPreviewWindow(app);
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_HSCROLL && reinterpret_cast<HWND>(lp) == GetDlgItem(dialog, 105)) {
        if (state->syncing) return TRUE;
        const unsigned value = static_cast<unsigned>(std::clamp<LRESULT>(SendDlgItemMessageW(dialog, 105, TBM_GETPOS, 0, 0), 0, 100));
        state->syncing = true;
        SetDlgItemInt(dialog, 104, value, FALSE);
        state->syncing = false;
        PreviewOutlineFromDialog(dialog, *state);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(wp) == 101 || LOWORD(wp) == 102) {
        const bool silhouette = IsDlgButtonChecked(dialog, 102) == BST_CHECKED;
        for (int id : {103, 104, 105, 106}) EnableWindow(GetDlgItem(dialog, id), silhouette);
        PreviewOutlineFromDialog(dialog, *state);
        return TRUE;
    }
    if (LOWORD(wp) == 104 && HIWORD(wp) == EN_CHANGE) {
        if (state->syncing) return TRUE;
        BOOL valid = FALSE;
        const unsigned value = GetDlgItemInt(dialog, 104, &valid, FALSE);
        if (!valid || value > 100) return TRUE;
        state->syncing = true;
        SendDlgItemMessageW(dialog, 105, TBM_SETPOS, TRUE, value);
        state->syncing = false;
        PreviewOutlineFromDialog(dialog, *state);
        return TRUE;
    }
    if (LOWORD(wp) != IDOK) return FALSE;
    const bool silhouette = IsDlgButtonChecked(dialog, 102) == BST_CHECKED;
    BOOL valid = FALSE;
    unsigned percent = GetDlgItemInt(dialog, 104, &valid, FALSE);
    if (!silhouette)
        percent = state->initialPercent;
    else if (!valid || percent > 100) {
        MessageBoxW(dialog, Local(app, {L"请输入 0 到 100 的整数。", L"Enter a whole number from 0 to 100.", L"0 から 100 の整数を入力してください。"}),
            Local(app, outlineTitle), MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(dialog, 104));
        return TRUE;
    }
    const auto mode = silhouette ? antialias::OutlineHull::Silhouette : antialias::OutlineHull::Classic;
    if (antialias::SetOutlineHull(app, mode, percent)) {
        RefreshPreviewWindow(app);
        EndDialog(dialog, IDOK);
    } else {
        MessageBoxW(dialog, Local(app, {L"无法保存模型轮廓线设置。", L"Could not save the outline settings.", L"輪郭線の設定を保存できませんでした。"}),
            Local(app, outlineTitle), MB_OK | MB_ICONERROR);
    }
    return TRUE;
}

// Grouped sections rendered as BS_GROUPBOX cards on the right detail pane.
// Empty sections are omitted automatically; Keyboard uses its own catalog +
// horizontal action bar layout.
struct SectionNames { Caption names[3]; int count; };
constexpr SectionNames sections[PageCount] = {
    {{{L"语言与翻译", L"Language & translation", L"言語と翻訳"},
      {L"窗口与显示", L"Window & display", L"ウィンドウと表示"}}, 2},
    {{{L"视口辅助", L"Viewport guides", L"ビュー補助"},
      {L"骨骼与姿态编辑", L"Bone & pose editing", L"ボーンとポーズ編集"}}, 2},
    {{{L"图形设备与抗锯齿", L"Graphics device & antialiasing", L"描画デバイスとアンチエイリアス"},
      {L"模型外观", L"Model appearance", L"モデル外観"}}, 2},
    {{}, 0},
    {{{L"历史与自动备份", L"History & automatic backup", L"履歴と自動バックアップ"},
      {L"全部设置迁移", L"Settings transfer", L"設定ファイルの移行"}}, 2},
};

struct Row {
    UINT command;
    HMENU submenu;
    UINT flags;
    std::wstring text;
    int section;
};
HMENU Help(MMDApp* app) {
    HMENU bar = GetMenu(app->MainWindow());
    for (int i = 0; i < GetMenuItemCount(bar); ++i) {
        HMENU popup = GetSubMenu(bar, i);
        if (popup && GetMenuState(popup, 201, MF_BYCOMMAND) != UINT(-1)) return popup;
    }
    return nullptr;
}
int Group(UINT id, HMENU submenu) {
    if (submenu && (id == kSkinningMenuId || GetMenuState(submenu, kRendererAutomaticId, MF_BYCOMMAND) != UINT(-1))) return Rendering;
    switch (id) {
    case 260: case 310: case 311: case 281: case 301: case 32817: return General;
    case 32810: case 32819: case 32820: return Viewport;
    case 34920: case 34921: return Rendering;
    case kCommand: case 32813: return Backup;
    default: return -1;
    }
}
int SectionOf(UINT id) {
    switch (id) {
    case 260: case 310: case 311: return 0;             // General: language & translation
    case 32817: case 281: case 301: return 1;           // General: window & display
    case 32810: case guideOpacity: return 0;            // Viewport: guides
    case 32819: case 32820: case legIkPole: return 1;   // Viewport: bone & pose editing
    case 34920: case 34921: return 0;                   // Rendering: graphics device & AA
    case outlineHull: return 1;                         // Rendering: model appearance
    case kCommand: case 32813: return 0;                // Backup: history & autosave
    case settingsImport: case settingsExport: return 1; // Backup: full settings transfer
    default: return 0;
    }
}
bool IsCheckboxCommand(UINT id) {
    switch (id) {
    case 311: case 281: case 301: case 32819: case 32820: case legIkPole: return true;
    default: return false;
    }
}
// Commands that toggle or cycle state without opening a MainWindow-owned modal
// dialog can be dispatched directly and refreshed in-place with zero flicker.
bool IsInPlaceCommand(UINT id) {
    switch (id) {
    case 260: case 310: case 311: case 281: case 301:
    case 32810: case 32819: case 32820: return true;
    default: return false;
    }
}

struct ParkedItem {
    int position;
    MENUITEMINFOW item;
    std::wstring label;
};
thread_local HMENU parkedMenu = nullptr;
thread_local std::vector<ParkedItem> parked;

bool ReadItem(HMENU menu, int index, ParkedItem& row) {
    row.position = index;
    row.item = {sizeof(MENUITEMINFOW)};
    row.item.fMask = MIIM_BITMAP | MIIM_CHECKMARKS | MIIM_DATA | MIIM_FTYPE | MIIM_ID |
                     MIIM_STATE | MIIM_STRING | MIIM_SUBMENU;
    if (!GetMenuItemInfoW(menu, index, TRUE, &row.item)) return false;
    row.label.resize(row.item.cch + 1);
    row.item.dwTypeData = row.label.data();
    row.item.cch = static_cast<UINT>(row.label.size());
    if (!GetMenuItemInfoW(menu, index, TRUE, &row.item)) return false;
    row.label.resize(row.item.cch);
    row.item.dwTypeData = nullptr;
    return true;
}

// Whether `popup` is a descendant submenu of `root`. Only the popups that are
// still attached count; parked items are no longer reachable from the menu.
bool PopupInside(HMENU root, HMENU popup) {
    const int count = GetMenuItemCount(root);
    for (int i = 0; i < count; ++i) {
        const HMENU child = GetSubMenu(root, i);
        if (!child) continue;
        if (child == popup || PopupInside(child, popup)) return true;
    }
    return false;
}

struct CenterState {
    MMDApp* app;
    int page = General;
    std::vector<Row> visibleRows;
    std::vector<HWND> dynamicControls;
    HWND catalog = nullptr;
    HFONT titleFont = nullptr;
};
void AddRow(std::vector<Row>& rows, MMDApp* app, UINT id, Caption caption, int section) {
    rows.push_back({id, nullptr, 0, Local(app, caption), section});
}
HWND CreateChild(HWND dlg, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
    LONG left, LONG top, LONG right, LONG bottom) {
    RECT bounds{left, top, right, bottom};
    MapDialogRect(dlg, &bounds);
    HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
        dlg, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    if (child) SendMessageW(child, WM_SETFONT, SendMessageW(dlg, WM_GETFONT, 0, 0), FALSE);
    return child;
}
void RefreshChrome(HWND dlg, const CenterState& state) {
    SetWindowTextW(dlg, Local(state.app, title));
    SetDlgItemTextW(dlg, IDCANCEL, Local(state.app, {L"关闭", L"Close", L"閉じる"}));
    SetDlgItemTextW(dlg, footerHintId, Local(state.app, {
        L"关闭后再次打开将保持当前页面",
        L"Reopening Settings returns to this page",
        L"閉じても次回同じページを開きます"}));
    HWND nav = GetDlgItem(dlg, navId);
    SendMessageW(nav, LB_RESETCONTENT, 0, 0);
    for (const auto page : pages)
        SendMessageW(nav, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Local(state.app, page)));
    SendMessageW(nav, LB_SETCURSEL, state.page, 0);
}
// The keyboard page lists the complete map: the rebindable actions first and
// then the shortcuts the legacy input pump consumes, so the page never looks
// like it only covers a handful of commands.
void FillShortcutCatalog(HWND dlg, CenterState& state, LONG left, LONG top, LONG right, LONG bottom) {
    state.catalog = CreateChild(dlg, L"LISTBOX", L"",
        WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | WS_BORDER | LBS_NOINTEGRALHEIGHT,
        catalogList, left, top, right, bottom);
    if (!state.catalog) return;
    state.dynamicControls.push_back(state.catalog);
    const int language = state.app->EnglishUI();
    const auto add = [&](const std::wstring& text) {
        SendMessageW(state.catalog, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    };
    add(Local(state.app, {L"── 可修改的快捷键 ──", L"── Editable shortcuts ──", L"── 変更できるショートカット ──"}));
    for (size_t i = 0; i < shortcut_settings::EditableActions().size(); ++i)
        add(shortcut_settings::EditableText(i, language));
    add(L"");
    add(Local(state.app, {L"── 固定快捷键（只读） ──", L"── Fixed shortcuts (read-only) ──",
        L"── 固定ショートカット（読み取り専用） ──"}));
    for (size_t i = 0; i < shortcut_settings::FixedShortcuts().size(); ++i)
        add(shortcut_settings::FixedText(i, language));
    SendMessageW(state.catalog, LB_SETHORIZONTALEXTENT, 760, 0);
}
void RefreshPage(HWND dlg, CenterState& state) {
    for (HWND child : state.dynamicControls)
        if (IsWindow(child)) DestroyWindow(child);
    state.dynamicControls.clear();
    state.visibleRows.clear();
    state.catalog = nullptr;
    state.page = std::clamp(state.page, 0, PageCount - 1);
    SetDlgItemTextW(dlg, headerTitleId, Local(state.app, pages[state.page]));
    SetDlgItemTextW(dlg, headerDescId, Local(state.app, pageDescriptions[state.page]));

    std::vector<Row> allRows;
    HMENU help = Help(state.app);
    for (int i = 0; i < GetMenuItemCount(help); ++i) {
        ParkedItem item;
        if (!ReadItem(help, i, item) || Group(item.item.wID, item.item.hSubMenu) != state.page) continue;
        if (item.item.wID == kCommand)
            item.label = Local(state.app, {L"撤销历史与资源预算…", L"Undo history and resource budgets…", L"履歴とリソース上限…"});
        if (item.item.hSubMenu) item.label.append(L"  ▾");
        else if ((item.item.fState & MFS_CHECKED) && !IsCheckboxCommand(item.item.wID)) item.label.insert(0, L"✓ ");
        allRows.push_back({item.item.wID, item.item.hSubMenu, item.item.fState, std::move(item.label),
            SectionOf(item.item.wID)});
    }
    if (state.page == Viewport) {
        AddRow(allRows, state.app, guideOpacity, {L"操作轴辅助线不透明度…", L"Axis guide opacity…", L"軸ガイドの不透明度…"}, 0);
        AddRow(allRows, state.app, legIkPole, {L"用 FK 旋转控制 IK 极向量", L"Control IK pole vectors with FK rotation",
            L"FK 回転で IK ポールベクトルを制御する"}, 1);
    }
    if (state.page == Rendering) {
        AddRow(allRows, state.app, outlineHull, {L"模型轮廓线…", L"Model outlines…", L"モデルの輪郭線…"}, 1);
    }
    if (state.page == Keyboard) {
        AddRow(allRows, state.app, keysEdit, {L"设置快捷键…", L"Configure shortcuts…", L"ショートカットを設定…"}, 0);
        AddRow(allRows, state.app, keysImport, {L"导入快捷键配置…", L"Import shortcuts…", L"ショートカットを読み込む…"}, 0);
        AddRow(allRows, state.app, keysExport, {L"导出快捷键配置…", L"Export shortcuts…", L"ショートカットを書き出す…"}, 0);
    }
    if (state.page == Backup) {
        AddRow(allRows, state.app, settingsImport, {L"导入所有设置…", L"Import all settings…", L"すべての設定を読み込む…"}, 1);
        AddRow(allRows, state.app, settingsExport, {L"导出所有设置…", L"Export all settings…", L"すべての設定を書き出す…"}, 1);
    }

    constexpr LONG detailLeft = 122;
    constexpr LONG detailRight = 460;
    if (state.page == Keyboard) {
        FillShortcutCatalog(dlg, state, detailLeft, 42, detailRight, 196);
        const size_t count = allRows.size();
        constexpr LONG gap = 7;
        const LONG buttonWidth = count ? (detailRight - detailLeft - gap * static_cast<LONG>(count - 1)) / static_cast<LONG>(count) : 0;
        for (size_t i = 0; i < count; ++i) {
            const LONG left = detailLeft + static_cast<LONG>(i) * (buttonWidth + gap);
            const LONG right = (i + 1 == count) ? detailRight : (left + buttonWidth);
            HWND button = CreateChild(dlg, L"BUTTON", allRows[i].text.c_str(),
                WS_TABSTOP | BS_PUSHBUTTON, firstButton + static_cast<int>(i), left, 202, right, 220);
            if (button) {
                EnableWindow(button, !(allRows[i].flags & MFS_DISABLED));
                state.dynamicControls.push_back(button);
            }
            state.visibleRows.push_back(allRows[i]);
        }
        return;
    }

    LONG cursorY = 42;
    const int sectionCount = sections[state.page].count;
    for (int sec = 0; sec < sectionCount; ++sec) {
        std::vector<const Row*> groupRows;
        for (const Row& row : allRows)
            if (row.section == sec) groupRows.push_back(&row);
        if (groupRows.empty()) continue;

        LONG contentHeight = 0;
        for (size_t i = 0; i < groupRows.size(); ++i) {
            const bool check = IsCheckboxCommand(groupRows[i]->command);
            contentHeight += check ? 14 : 18;
            if (i + 1 < groupRows.size()) contentHeight += 4;
        }
        const LONG groupHeight = 14 + contentHeight + 8;
        HWND group = CreateChild(dlg, L"BUTTON", Local(state.app, sections[state.page].names[sec]),
            BS_GROUPBOX, -1, detailLeft, cursorY, detailRight, cursorY + groupHeight);
        if (group) state.dynamicControls.push_back(group);

        LONG rowY = cursorY + 14;
        for (const Row* row : groupRows) {
            const bool check = IsCheckboxCommand(row->command);
            const LONG rowH = check ? 14 : 18;
            const int ctrlId = firstButton + static_cast<int>(state.visibleRows.size());
            if (row->command == 260) {
                HWND label = CreateChild(dlg, L"STATIC",
                    Local(state.app, {L"界面语言", L"Interface language", L"表示言語"}),
                    SS_LEFT | SS_CENTERIMAGE, -1, detailLeft + 10, rowY, detailLeft + 92, rowY + rowH);
                if (label) state.dynamicControls.push_back(label);
                HWND combo = CreateChild(dlg, L"COMBOBOX", L"",
                    WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                    ctrlId, detailLeft + 96, rowY + 1, detailRight - 10, rowY + 90);
                if (combo) {
                    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"日本語"));
                    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
                    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"简体中文"));
                    SendMessageW(combo, CB_SETCURSEL, std::clamp<int>(state.app->EnglishUI(), 0, 2), 0);
                    EnableWindow(combo, !(row->flags & MFS_DISABLED));
                    state.dynamicControls.push_back(combo);
                }
            } else {
                HWND control = CreateChild(dlg, L"BUTTON", row->text.c_str(),
                    WS_TABSTOP | (check ? BS_AUTOCHECKBOX : BS_PUSHBUTTON),
                    ctrlId, detailLeft + 10, rowY, detailRight - 10, rowY + rowH);
                if (control) {
                    if (check) {
                        const bool checked = row->command == legIkPole
                            ? viewport_corner_settings::LegIkPoleEnabled()
                            : ((row->flags & MFS_CHECKED) != 0);
                        SendMessageW(control, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
                    }
                    EnableWindow(control, !(row->flags & MFS_DISABLED));
                    state.dynamicControls.push_back(control);
                }
            }
            state.visibleRows.push_back(*row);
            rowY += rowH + 4;
        }
        cursorY += groupHeight + 8;
    }
}
void TransferAll(HWND dlg, CenterState& state, bool importing) {
    wchar_t file[32768] = L"MMS-settings.json";
    OPENFILENAMEW ofn{sizeof ofn};
    ofn.hwndOwner = dlg; ofn.lpstrFile = file; ofn.nMaxFile = _countof(file);
    ofn.lpstrFilter = L"JSON (*.json)\0*.json\0\0"; ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
        (importing ? OFN_FILEMUSTEXIST : OFN_OVERWRITEPROMPT);
    if (!(importing ? GetOpenFileNameW(&ofn) : GetSaveFileNameW(&ofn))) return;
    if (importing && MessageBoxW(dlg, Local(state.app, {L"用此文件替换当前全部设置？",
        L"Replace all current settings with this file?", L"現在の設定をこのファイルで置き換えますか？"}),
        Local(state.app, title), MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) return;
    const auto validSection = [](std::string_view name, std::string_view json) {
        return name != "shortcuts" || shortcut_settings::ValidSection(json);
    };
    if (system_settings::Store(system_settings::Path()).Transfer(file, importing, validSection) != system_settings::Result::Ok) {
        MessageBoxW(dlg, Local(state.app, {L"操作失败，请检查文件格式和读写权限。",
            L"Could not transfer settings. Check the file format and permissions.", L"設定ファイルの形式とアクセス権を確認してください。"}),
            Local(state.app, title), MB_OK | MB_ICONERROR);
    } else if (importing) {
        shortcut_settings::Reload();
        viewport_corner_settings::Reload();
        MessageBoxW(dlg, Local(state.app, {L"设置已导入。重新启动 MMS 后所有设置均会生效。",
            L"Settings imported. Restart MMS to apply all preferences.", L"設定を読み込みました。すべてを反映するには MMS を再起動してください。"}),
            Local(state.app, title), MB_OK | MB_ICONINFORMATION);
    }
}
INT_PTR CALLBACK CenterProcedure(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        auto* state = reinterpret_cast<CenterState*>(GetWindowLongPtrW(dlg, DWLP_USER));
        if (msg == WM_INITDIALOG) {
            state = reinterpret_cast<CenterState*>(lp);
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            state->dynamicControls.clear();
            state->visibleRows.clear();
            state->catalog = nullptr;
            state->titleFont = nullptr;
            state->page = std::clamp(state->page, 0, PageCount - 1);
            if (HFONT baseFont = reinterpret_cast<HFONT>(SendMessageW(dlg, WM_GETFONT, 0, 0))) {
                LOGFONTW lf{};
                if (GetObjectW(baseFont, sizeof(lf), &lf)) {
                    lf.lfWeight = FW_SEMIBOLD;
                    if (lf.lfHeight < 0) lf.lfHeight -= 2;
                    else if (lf.lfHeight > 0) lf.lfHeight += 2;
                    state->titleFont = CreateFontIndirectW(&lf);
                    if (state->titleFont)
                        SendDlgItemMessageW(dlg, headerTitleId, WM_SETFONT, reinterpret_cast<WPARAM>(state->titleFont), FALSE);
                }
            }
            RECT itemUnit{0, 0, 0, 14};
            MapDialogRect(dlg, &itemUnit);
            if (itemUnit.bottom > 0)
                SendDlgItemMessageW(dlg, navId, LB_SETITEMHEIGHT, 0, itemUnit.bottom);
            RefreshChrome(dlg, *state);
            RefreshPage(dlg, *state);
            return TRUE;
        }
        if (msg == WM_DESTROY) {
            if (state && state->titleFont) {
                DeleteObject(state->titleFont);
                state->titleFont = nullptr;
            }
            return FALSE;
        }
        if (msg == WM_DRAWITEM) {
            auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (dis && dis->CtlID == navId && dis->itemID != static_cast<UINT>(-1)) {
                const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                FillRect(dis->hDC, &dis->rcItem, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
                const int len = static_cast<int>(SendMessageW(dis->hwndItem, LB_GETTEXTLEN, dis->itemID, 0));
                if (len > 0) {
                    std::wstring label(static_cast<size_t>(len) + 1, L'\0');
                    SendMessageW(dis->hwndItem, LB_GETTEXT, dis->itemID, reinterpret_cast<LPARAM>(label.data()));
                    label.resize(static_cast<size_t>(len));
                    const COLORREF oldText = SetTextColor(dis->hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
                    const int oldBk = SetBkMode(dis->hDC, TRANSPARENT);
                    RECT textRc = dis->rcItem;
                    textRc.left += MulDiv(6, GetDeviceCaps(dis->hDC, LOGPIXELSX), 96);
                    textRc.right -= MulDiv(4, GetDeviceCaps(dis->hDC, LOGPIXELSX), 96);
                    DrawTextW(dis->hDC, label.c_str(), len, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                    SetBkMode(dis->hDC, oldBk);
                    SetTextColor(dis->hDC, oldText);
                }
                if ((dis->itemState & ODS_FOCUS) && !(dis->itemState & ODS_NOFOCUSRECT))
                    DrawFocusRect(dis->hDC, &dis->rcItem);
                return TRUE;
            }
            return FALSE;
        }
        if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
            if (state) lastCenterPage = std::clamp(state->page, 0, PageCount - 1);
            EndDialog(dlg, 0);
            return TRUE;
        }
        if (msg != WM_COMMAND || !state) return FALSE;
        const int id = LOWORD(wp);
        if (id == navId && HIWORD(wp) == LBN_SELCHANGE) {
            const LRESULT selected = SendDlgItemMessageW(dlg, navId, LB_GETCURSEL, 0, 0);
            if (selected >= 0 && selected < PageCount) {
                state->page = static_cast<int>(selected);
                lastCenterPage = state->page;
                RefreshPage(dlg, *state);
            }
            return TRUE;
        }
        if (id < firstButton || id - firstButton >= static_cast<int>(state->visibleRows.size())) return FALSE;
        const Row row = state->visibleRows[id - firstButton];
        if (row.command == 260) {
            if (HIWORD(wp) != CBN_SELCHANGE) return FALSE;
            const LRESULT sel = SendDlgItemMessageW(dlg, id, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel <= 2 && sel != state->app->EnglishUI()) {
                state->app->state.englishUI = static_cast<std::uint8_t>((sel + 2) % 3);
                SendMessageW(state->app->MainWindow(), WM_COMMAND, 260, 0);
                RefreshChrome(dlg, *state);
                RefreshPage(dlg, *state);
            }
            return TRUE;
        }
        if (HIWORD(wp) != BN_CLICKED) return FALSE;
        if (row.submenu) {
            RECT rect{};
            GetWindowRect(GetDlgItem(dlg, id), &rect);
            const UINT cmd = TrackPopupMenuEx(row.submenu, TPM_RETURNCMD | TPM_NONOTIFY,
                rect.left, rect.bottom, dlg, nullptr);
            if (cmd) {
                SendMessageW(state->app->MainWindow(), WM_COMMAND, cmd, 0);
                RefreshPage(dlg, *state);
            }
        } else if (row.command == keysEdit) {
            shortcut_settings::Show(state->app, dlg);
            RefreshPage(dlg, *state);
        } else if (row.command == keysImport || row.command == keysExport) {
            shortcut_settings::Transfer(state->app, dlg, row.command == keysImport);
            RefreshPage(dlg, *state);
        } else if (row.command == legIkPole) {
            if (!viewport_corner_settings::SetLegIkPoleEnabled(IsDlgButtonChecked(dlg, id) == BST_CHECKED)) {
                CheckDlgButton(dlg, id, viewport_corner_settings::LegIkPoleEnabled() ? BST_CHECKED : BST_UNCHECKED);
                MessageBoxW(dlg, Local(state->app, {L"未能保存IK 极向量设置。", L"Could not save the IK pole setting.",
                    L"IK ポールの設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            } else {
                RefreshPreviewWindow(state->app);
            }
        } else if (row.command == guideOpacity) {
            viewport_corner_settings::ShowGuideOpacityDialog(state->app, dlg);
        } else if (row.command == outlineHull) {
            INITCOMMONCONTROLSEX icc{sizeof icc, ICC_BAR_CLASSES};
            InitCommonControlsEx(&icc);
            antialias::Initialize(state->app);
            OutlineHullDialog outlineState{
                state->app,
                state->app->antialiasing.outlineHull,
                unsigned(state->app->antialiasing.outlinePushBack * 100.f + .5f),
            };
            DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(9283),
                dlg, OutlineHullProcedure, reinterpret_cast<LPARAM>(&outlineState));
        } else if (row.command == settingsImport || row.command == settingsExport) {
            TransferAll(dlg, *state, row.command == settingsImport);
        } else if (IsInPlaceCommand(row.command)) {
            SendMessageW(state->app->MainWindow(), WM_COMMAND, row.command, 0);
            if (row.command == 260) RefreshChrome(dlg, *state);
            RefreshPage(dlg, *state);
        } else {
            lastCenterPage = std::clamp(state->page, 0, PageCount - 1);
            EndDialog(dlg, row.command);
        }
        return TRUE;
    } catch (...) {
        EndDialog(dlg, 0);
        return TRUE;
    }
}
void ShowSettingsCenter(MMDApp* app) {
    RestoreHelpPopup();
    CenterState state{app, std::clamp(lastCenterPage, 0, PageCount - 1)};
    while (IsWindow(app->MainWindow())) {
        const auto command = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(9280), app->MainWindow(),
            CenterProcedure, reinterpret_cast<LPARAM>(&state));
        lastCenterPage = std::clamp(state.page, 0, PageCount - 1);
        if (command <= 0) break;
        state.visibleRows.clear();
        state.dynamicControls.clear();
        state.catalog = nullptr;
        state.titleFont = nullptr;
        SendMessageW(app->MainWindow(), WM_COMMAND, command, 0);
    }
}
} // namespace

// Legacy integrations query native command state, including while no menu is
// visible. Park only host-owned settings during display of the Help popup.
HMENU DisplayedHelpPopup() { return parkedMenu; }
bool IsDisplayedHelpSubmenu(HMENU popup) {
    if (!parkedMenu || !popup || popup == parkedMenu || !IsMenu(parkedMenu)) return false;
    return PopupInside(parkedMenu, popup);
}
void RestoreHelpPopup(HMENU popup) {
    if (!parkedMenu || (popup && popup != parkedMenu)) return;
    if (IsMenu(parkedMenu)) {
        for (auto it = parked.rbegin(); it != parked.rend(); ++it) {
            it->item.dwTypeData = it->label.data();
            InsertMenuItemW(parkedMenu, it->position, TRUE, &it->item);
        }
    }
    parked.clear();
    parkedMenu = nullptr;
}
void PrepareHelpPopup(MMDApp* app, HMENU popup) {
    if (!app || popup != Help(app) || !popup) return;
    // The popup is already parked and on display. Restoring and re-parking it
    // here would re-lay the visible menu out in its long form first.
    if (parkedMenu == popup) return;
    RestoreHelpPopup();
    const int count = GetMenuItemCount(popup);
    parked.reserve(count);
    parkedMenu = popup;
    bool keepSeparator = false;
    for (int i = count - 1; i >= 0; --i) {
        ParkedItem item;
        if (!ReadItem(popup,i,item)) continue;
        const bool separator = (item.item.fType & MFT_SEPARATOR) || (!item.item.wID && !item.item.hSubMenu && item.label.empty());
        if (Group(item.item.wID,item.item.hSubMenu) < 0 && !(separator && !keepSeparator)) {
            keepSeparator = !separator;
            continue;
        }
        if (RemoveMenu(popup,i,MF_BYPOSITION)) parked.push_back(std::move(item));
    }
}
#else
HMENU DisplayedHelpPopup() { return nullptr; }
bool IsDisplayedHelpSubmenu(HMENU) { return false; }
void RestoreHelpPopup(HMENU) {}
void PrepareHelpPopup(MMDApp*, HMENU) {}
#endif
} // namespace mikumikustudio::system_settings_ui
