#include <commdlg.h>
#include <string>
#include <vector>
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "mikumikustudio/skinning_menu.hpp"

namespace mikumikustudio::system_settings_ui {
#if !MMD_ORIGINAL_PROFILE
namespace {
enum Page { General, Viewport, Hardware, Keyboard, Configuration, PageCount };
constexpr int navId = 601, subNavId = 60013, firstButton = 620, catalogList = 60012;
constexpr UINT guideOpacity = 60001, keysEdit = 60002, keysImport = 60003,
    keysExport = 60004, settingsImport = 60005, settingsExport = 60006, legIkPole = 60007;

struct Caption { const wchar_t* zh; const wchar_t* en; const wchar_t* ja; };
const wchar_t* Local(MMDApp* app, Caption text) {
    return app->EnglishUI() == 2 ? text.zh : app->EnglishUI() ? text.en : text.ja;
}
constexpr Caption pages[] = {
    {L"常规", L"General", L"一般"}, {L"视口与编辑", L"Viewport and editing", L"表示と編集"},
    {L"图形设备", L"Graphics devices", L"描画デバイス"}, {L"快捷键", L"Keyboard shortcuts", L"ショートカット"},
    {L"导入与导出", L"Import and export", L"インポートとエクスポート"}
};
constexpr Caption title{L"设置", L"Settings", L"設定"};

// Second-level categories. A page with a single category shows its rows in
// the detail column directly; a page with two or more adds the middle column.
struct CategoryNames { Caption names[4]; int count; };
constexpr CategoryNames categories[PageCount] = {
    {{{L"语言", L"Language", L"言語"},
      {L"窗口与文件", L"Window and files", L"ウィンドウとファイル"},
      {L"撤销与备份", L"Undo and backup", L"履歴とバックアップ"}}, 3},
    {{{L"视图操作", L"View operation", L"ビュー操作"},
      {L"显示与缩放", L"Display and zoom", L"表示と拡大"},
      {L"编辑", L"Editing", L"編集"}}, 3},
    {{{L"渲染设备", L"Rendering device", L"描画デバイス"}}, 1},
    {{{L"快捷键一览", L"Shortcut list", L"ショートカット一覧"},
      {L"导入与导出", L"Import and export", L"読み込みと書き出し"}}, 2},
    {{{L"设置文件", L"Settings file", L"設定ファイル"}}, 1},
};

struct Row {
    UINT command;
    HMENU submenu;
    UINT flags;
    std::wstring text;
    int category;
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
    if (submenu && (id == kSkinningMenuId || GetMenuState(submenu, kRendererAutomaticId, MF_BYCOMMAND) != UINT(-1))) return Hardware;
    switch (id) {
    case 260: case 310: case 311: case 281: case 301: case kCommand: case 32813: return General;
    case 32810: case 32817: case 32819: case 32820: return Viewport;
    case 34920: case 34921: return Hardware;
    default: return -1;
    }
}
// Which second-level category a row belongs to. The ids are unique across
// pages, so one switch covers menu-derived and page-specific rows alike.
int CategoryOf(UINT id) {
    switch (id) {
    case 260: case 310: case 311: return 0;             // General: language
    case 281: case 301: return 1;                       // General: window and files
    case kCommand: case 32813: return 2;                // General: undo and backup
    case 32819: case 32820: case 32810: return 0;       // Viewport: view operation
    case 32817: case guideOpacity: return 1;            // Viewport: display and zoom
    case legIkPole: return 2;                           // Viewport: editing
    case keysEdit: return 0;                            // Keyboard: shortcut list
    case keysImport: case keysExport: return 1;         // Keyboard: import and export
    default: return 0;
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
    int category = 0;
    size_t buttons = 0;
    std::vector<Row> rows;
    HWND catalog = nullptr;
    HWND subnav = nullptr;
};
void AddRow(CenterState& state, UINT id, Caption caption, int category) {
    state.rows.push_back({id, nullptr, 0, Local(state.app, caption), category});
}
std::vector<const Row*> VisibleRows(const CenterState& state) {
    std::vector<const Row*> visible;
    for (const Row& row : state.rows)
        if (row.category == state.category) visible.push_back(&row);
    return visible;
}
// The keyboard page lists the complete map: the rebindable actions first and
// then the shortcuts the legacy input pump consumes, so the page never looks
// like it only covers a handful of commands.
LONG FillShortcutCatalog(HWND dlg, CenterState& state, LONG left, LONG width) {
    RECT bounds{left, 10, left + width, 150};
    MapDialogRect(dlg, &bounds);
    state.catalog = CreateWindowExW(0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | WS_BORDER | LBS_NOINTEGRALHEIGHT,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, dlg,
        reinterpret_cast<HMENU>(INT_PTR(catalogList)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(state.catalog, WM_SETFONT, SendMessageW(dlg, WM_GETFONT, 0, 0), FALSE);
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
    SendMessageW(state.catalog, LB_SETHORIZONTALEXTENT, 900, 0);
    return 160;
}
void RefreshPage(HWND dlg, CenterState& state) {
    for (size_t i = 0; i < state.buttons; ++i) DestroyWindow(GetDlgItem(dlg, firstButton + static_cast<int>(i)));
    state.buttons = 0;
    state.rows.clear();
    if (state.catalog) { DestroyWindow(state.catalog); state.catalog = nullptr; }
    if (state.subnav) { DestroyWindow(state.subnav); state.subnav = nullptr; }
    const int categoryCount = categories[state.page].count;
    if (state.category >= categoryCount) state.category = 0;
    HMENU help = Help(state.app);
    for (int i = 0; i < GetMenuItemCount(help); ++i) {
        ParkedItem item;
        if (!ReadItem(help, i, item) || Group(item.item.wID, item.item.hSubMenu) != state.page) continue;
        if (item.item.wID == kCommand)
            item.label = Local(state.app, {L"撤销历史与资源预算…", L"Undo history and resource budgets…", L"履歴とリソース上限…"});
        if (item.item.fState & MFS_CHECKED) item.label.insert(0, L"✓ ");
        state.rows.push_back({item.item.wID, item.item.hSubMenu, item.item.fState, item.label,
            CategoryOf(item.item.wID)});
    }
    if (state.page == Viewport) {
        AddRow(state, guideOpacity, {L"操作轴辅助线不透明度…", L"Axis guide opacity…", L"軸ガイドの不透明度…"}, 1);
        AddRow(state, legIkPole, {L"用 FK 旋转控制 IK 极向量", L"Control IK pole vectors with FK rotation",
            L"FK 回転で IK ポールベクトルを制御する"}, 2);
    }
    if (state.page == Keyboard) {
        AddRow(state, keysEdit, {L"设置快捷键…", L"Configure shortcuts…", L"ショートカットを設定…"}, 0);
        AddRow(state, keysImport, {L"导入快捷键配置…", L"Import shortcuts…", L"ショートカットを読み込む…"}, 1);
        AddRow(state, keysExport, {L"导出快捷键配置…", L"Export shortcuts…", L"ショートカットを書き出す…"}, 1);
    }
    if (state.page == Configuration) {
        AddRow(state, settingsImport, {L"导入所有设置…", L"Import all settings…", L"すべての設定を読み込む…"}, 0);
        AddRow(state, settingsExport, {L"导出所有设置…", L"Export all settings…", L"すべての設定を書き出す…"}, 0);
    }
    LONG detailLeft = 116;
    constexpr LONG detailRight = 552;
    if (categoryCount > 1) {
        RECT bounds{114, 10, 218, 206};
        MapDialogRect(dlg, &bounds);
        state.subnav = CreateWindowExW(0, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_BORDER | LBS_NOTIFY,
            bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, dlg,
            reinterpret_cast<HMENU>(INT_PTR(subNavId)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(state.subnav, WM_SETFONT, SendMessageW(dlg, WM_GETFONT, 0, 0), FALSE);
        for (int i = 0; i < categoryCount; ++i) {
            const wchar_t* name = Local(state.app, categories[state.page].names[i]);
            SendMessageW(state.subnav, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        }
        SendMessageW(state.subnav, LB_SETCURSEL, state.category, 0);
        detailLeft = 226;
    }
    LONG firstY = 10;
    if (state.page == Keyboard && state.category == 0)
        firstY = FillShortcutCatalog(dlg, state, detailLeft, detailRight - detailLeft);
    const auto visible = VisibleRows(state);
    for (size_t i = 0; i < visible.size(); ++i) {
        const Row& row = *visible[i];
        const LONG y = firstY + static_cast<LONG>(i) * 24;
        RECT bounds{detailLeft, y, detailRight, y + 20};
        MapDialogRect(dlg, &bounds);
        HWND button = CreateWindowExW(0, L"BUTTON", row.text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            (row.command == legIkPole ? BS_AUTOCHECKBOX : BS_PUSHBUTTON), bounds.left, bounds.top,
            bounds.right - bounds.left, bounds.bottom - bounds.top, dlg,
            reinterpret_cast<HMENU>(INT_PTR(firstButton + i)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(button, WM_SETFONT, SendMessageW(dlg, WM_GETFONT, 0, 0), FALSE);
        if (row.command == legIkPole)
            SendMessageW(button, BM_SETCHECK, viewport_corner_settings::LegIkPoleEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
        EnableWindow(button, !(row.flags & MFS_DISABLED));
        state.buttons = i + 1;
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
            SetWindowTextW(dlg, Local(state->app, title));
            SetDlgItemTextW(dlg, IDCANCEL, Local(state->app, {L"关闭", L"Close", L"閉じる"}));
            state->catalog = nullptr;
            state->subnav = nullptr;
            state->buttons = 0;
            for (const auto page : pages) SendDlgItemMessageW(dlg,navId,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(Local(state->app,page)));
            SendDlgItemMessageW(dlg,navId,LB_SETCURSEL,state->page,0);
            RefreshPage(dlg,*state);
            return TRUE;
        }
        if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) { EndDialog(dlg,0); return TRUE; }
        if (msg != WM_COMMAND || !state) return FALSE;
        const int id = LOWORD(wp);
        if (id == navId && HIWORD(wp) == LBN_SELCHANGE) {
            state->page = static_cast<int>(SendDlgItemMessageW(dlg,navId,LB_GETCURSEL,0,0));
            state->category = 0;
            RefreshPage(dlg,*state);
            return TRUE;
        }
        if (id == subNavId && HIWORD(wp) == LBN_SELCHANGE) {
            const LRESULT selected = SendDlgItemMessageW(dlg,subNavId,LB_GETCURSEL,0,0);
            state->category = selected < 0 ? 0 : static_cast<int>(selected);
            RefreshPage(dlg,*state);
            return TRUE;
        }
        const auto visible = VisibleRows(*state);
        if (id < firstButton || id - firstButton >= static_cast<int>(visible.size()) || HIWORD(wp) != BN_CLICKED) return FALSE;
        const Row row = *visible[id-firstButton];
        if (row.submenu) {
            RECT rect{};
            GetWindowRect(GetDlgItem(dlg,id), &rect);
            const UINT cmd = TrackPopupMenuEx(row.submenu, TPM_RETURNCMD | TPM_NONOTIFY,
                rect.left,rect.bottom,dlg,nullptr);
            if (cmd) EndDialog(dlg,cmd);
        } else if (row.command == keysEdit) shortcut_settings::Show(state->app, dlg);
        else if (row.command == keysImport || row.command == keysExport) shortcut_settings::Transfer(state->app, dlg, row.command == keysImport);
        else if (row.command == legIkPole) {
            if (!viewport_corner_settings::SetLegIkPoleEnabled(IsDlgButtonChecked(dlg, id) == BST_CHECKED)) {
                CheckDlgButton(dlg, id, viewport_corner_settings::LegIkPoleEnabled() ? BST_CHECKED : BST_UNCHECKED);
                MessageBoxW(dlg, Local(state->app, {L"未能保存IK 极向量设置。", L"Could not save the IK pole setting.",
                    L"IK ポールの設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            } else {
                InvalidateRect(state->app->MainWindow(), &state->app->ViewportRect(), FALSE);
                if (auto floating = state->app->FloatingWindow()) InvalidateRect(floating, nullptr, FALSE);
            }
        }
        else if (row.command == guideOpacity) viewport_corner_settings::ShowGuideOpacityDialog(state->app,dlg);
        else if (row.command == settingsImport || row.command == settingsExport) TransferAll(dlg,*state,row.command == settingsImport);
        else EndDialog(dlg,row.command);
        return TRUE;
    } catch (...) {
        EndDialog(dlg,0);
        return TRUE;
    }
}
void ShowSettingsCenter(MMDApp* app) {
    RestoreHelpPopup();
    CenterState state{app};
    while (IsWindow(app->MainWindow())) {
        const auto command = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(9280), app->MainWindow(),
            CenterProcedure, reinterpret_cast<LPARAM>(&state));
        if (command <= 0) break;
        state.rows.clear();
        state.buttons = 0;
        state.catalog = nullptr;
        state.subnav = nullptr;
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
