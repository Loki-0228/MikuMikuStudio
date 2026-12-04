#include <commctrl.h>
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
namespace {
int centerVisits = 0;
int outlineVisits = 0;
MMDApp* centerApp = nullptr;
LRESULT CALLBACK InspectCenter(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0) {
        auto* message = reinterpret_cast<CWPRETSTRUCT*>(lp);
        if (message->message == WM_INITDIALOG && GetDlgItem(message->hwnd, 601)) {
            ++centerVisits;
            HWND dialog = message->hwnd;
            HWND nav = GetDlgItem(dialog, 601);
            Check(SendMessageW(nav, LB_GETCOUNT, 0, 0) == 5, "settings center has five first-level categories");
            const auto selectPage = [&](int page) {
                SendMessageW(nav, LB_SETCURSEL, page, 0);
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(601, LBN_SELCHANGE), reinterpret_cast<LPARAM>(nav));
            };
            const auto categoryCount = [&]() {
                HWND subnav = GetDlgItem(dialog, 60013);
                return subnav ? static_cast<int>(SendMessageW(subnav, LB_GETCOUNT, 0, 0)) : 0;
            };
            const auto selectCategory = [&](int category) {
                HWND subnav = GetDlgItem(dialog, 60013);
                Check(subnav != nullptr, "multi-category page has a second-level column");
                SendMessageW(subnav, LB_SETCURSEL, category, 0);
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(60013, LBN_SELCHANGE), reinterpret_cast<LPARAM>(subnav));
            };
            const auto row = [&](int id, wchar_t* text) { GetDlgItemTextW(dialog, id, text, 128); };
            wchar_t text[128]{};
            selectPage(0);
            Check(categoryCount() == 3, "general page has three second-level categories");
            selectCategory(1);
            row(620, text);
            Check(wcsstr(text, L"Previous directory") != nullptr, "window category keeps the previous-directory row");
            selectCategory(2);
            row(620, text);
            Check(wcsstr(text, L"Undo history") != nullptr, "backup category starts with the undo/history row");
            selectPage(1);
            Check(categoryCount() == 3, "viewport page has three second-level categories");
            Check(GetDlgItem(dialog, 620) == nullptr, "empty view-operation category shows no rows");
            selectCategory(1);
            row(620, text);
            Check(wcsstr(text, L"opacity") != nullptr, "display category keeps the axis guide opacity row");
            row(621, text);
            Check(wcsstr(text, L"Model outlines") != nullptr, "display settings expose the outline hull dialog");
            SendMessageW(GetDlgItem(dialog, 621), BM_CLICK, 0, 0);
            Check(centerApp->antialiasing.outlineHull == antialias::OutlineHull::Classic &&
                  centerApp->antialiasing.outlinePushBack == .25f,
                  "canceling the outline dialog reverts live preview to classic and 25%");
            SendMessageW(GetDlgItem(dialog, 621), BM_CLICK, 0, 0);
            const auto hull = Section("outlineHull");
            Check(hull.At("mode").UInt() == 1 && hull.At("pushBackPercent").UInt() == 38,
                "choosing silhouette in the settings center persists the new ratio");
            selectCategory(2);
            const HWND pole = GetDlgItem(dialog, 620);
            Check(pole != nullptr, "editing category has the IK pole checkbox");
            Check(IsDlgButtonChecked(dialog, 620) == BST_UNCHECKED && !viewport_corner_settings::LegIkPoleEnabled(),
                  "IK poles default to off");
            SendMessageW(pole, BM_CLICK, 0, 0);
            Check(IsDlgButtonChecked(dialog, 620) == BST_CHECKED && viewport_corner_settings::LegIkPoleEnabled() &&
                      Section("viewport").At("legIkPoleEnabled").text == "true", "explicit opt-in persists immediately");
            viewport_corner_settings::Reload();
            Check(viewport_corner_settings::LegIkPoleEnabled(), "explicit opt-in survives settings reload");
            SendMessageW(pole, BM_CLICK, 0, 0);
            Check(!viewport_corner_settings::LegIkPoleEnabled(), "disable IK poles through settings");
            selectPage(2);
            Check(GetDlgItem(dialog, 60013) == nullptr, "single-category page hides the second-level column");
            row(620, text);
            Check(wcsstr(text, L"Processors") != nullptr, "hardware retains the processor submenu");
            selectPage(3);
            Check(categoryCount() == 2, "shortcut page has two second-level categories");
            row(620, text);
            Check(wcsstr(text, L"shortcuts") != nullptr, "shortcut list category keeps the edit button");
            const HWND catalog = GetDlgItem(dialog, 60012);
            Check(catalog != nullptr, "shortcuts page lists the complete catalog");
            const LRESULT count = SendMessageW(catalog, LB_GETCOUNT, 0, 0);
            Check(count == static_cast<LRESULT>(2 + shortcut_settings::EditableActions().size() + 1 +
                                               shortcut_settings::FixedShortcuts().size()),
                  "catalog lists every editable and fixed shortcut");
            bool hasUndo = false, hasEditableHeader = false;
            for (LRESULT index = 0; index < count; ++index) {
                wchar_t item[512]{};
                SendMessageW(catalog, LB_GETTEXT, index, reinterpret_cast<LPARAM>(item));
                if (index == 0 && wcsstr(item, L"Editable")) hasEditableHeader = true;
                if (wcsstr(item, L"Ctrl+Z")) hasUndo = true;
            }
            Check(hasEditableHeader && hasUndo, "catalog separates editable rows and names the fixed undo chord");
            selectCategory(1);
            Check(GetDlgItem(dialog, 60012) == nullptr, "transfer category hides the shortcut catalog");
            row(620, text);
            Check(wcsstr(text, L"Import shortcuts") != nullptr, "shortcut transfer shows the import row");
            row(621, text);
            Check(wcsstr(text, L"Export shortcuts") != nullptr, "shortcut transfer shows the export row");
            selectPage(4);
            Check(GetDlgItem(dialog, 60013) == nullptr, "import/export page hides the second-level column");
            row(620, text);
            Check(wcsstr(text, L"Import all") != nullptr, "all-settings transfer has the import button");
            row(621, text);
            Check(wcsstr(text, L"Export all") != nullptr, "all-settings transfer has the export button");
            PostMessageW(dialog, WM_CLOSE, 0, 0);
        } else if (message->message == WM_INITDIALOG && GetDlgItem(message->hwnd, 105) &&
                   GetDlgItem(message->hwnd, 104) &&
                   GetDlgItem(GetWindow(message->hwnd, GW_OWNER), 60013)) {
            ++outlineVisits;
            const HWND dialog = message->hwnd;
            const HWND slider = GetDlgItem(dialog, 105);
            Check(IsDlgButtonChecked(dialog, 101) && !IsWindowEnabled(GetDlgItem(dialog, 104)) && !IsWindowEnabled(slider),
                "classic hull is selected and its inactive push-back slider and input are disabled");
            SendMessageW(GetDlgItem(dialog, 102), BM_CLICK, 0, 0);
            Check(IsWindowEnabled(GetDlgItem(dialog, 104)) && IsWindowEnabled(slider),
                "selecting silhouette enables the slider and numeric input");
            Check(centerApp->antialiasing.outlineHull == antialias::OutlineHull::Silhouette,
                "selecting silhouette updates live preview immediately");
            if (outlineVisits == 1) {
                SendMessageW(slider, TBM_SETPOS, TRUE, 62);
                SendMessageW(dialog, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 62), reinterpret_cast<LPARAM>(slider));
                Check(GetDlgItemInt(dialog, 104, nullptr, FALSE) == 62 &&
                      centerApp->antialiasing.outlinePushBack == .62f,
                      "dragging the slider syncs the numeric box and live preview immediately");
                PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
            } else {
                SendMessageW(slider, TBM_SETPOS, TRUE, 38);
                SendMessageW(dialog, WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 38), reinterpret_cast<LPARAM>(slider));
                Check(GetDlgItemInt(dialog, 104, nullptr, FALSE) == 38 &&
                      centerApp->antialiasing.outlinePushBack == .38f,
                      "second visit slider drag syncs input and live preview before OK");
                PostMessageW(dialog, WM_COMMAND, IDOK, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
void SettingsCenterChecks() {
    auto app = std::make_unique<MMDApp>();
    centerApp = app.get();
    outlineVisits = 0;
    app->EnglishUI() = 1;
    HWND main = CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,0,0,60,60,nullptr,nullptr,nullptr,nullptr);
    Check(main != nullptr, "create hidden center owner");
    app->Hwnd() = main;
    HMENU bar = CreateMenu(), help = CreatePopupMenu(), hardware = CreatePopupMenu();
    AppendMenuW(hardware,MF_STRING,33000,L"Automatic");
    AppendMenuW(help,MF_CHECKED | MF_STRING,301,L"Previous directory");
    MENUITEMINFOW item{sizeof item};
    item.fMask = MIIM_STRING | MIIM_ID | MIIM_SUBMENU;
    item.dwTypeData = const_cast<wchar_t*>(L"Processors");
    item.wID = 32000;
    item.hSubMenu = hardware;
    InsertMenuItemW(help,1,TRUE,&item);
    AppendMenuW(help,MF_STRING,201,L"About");
    AppendMenuW(help,MF_STRING,25001,L"Plugin command");
    // A submenu that is not one of the parked settings rows stays on display,
    // so its initialization can be told apart from the Help popup's own.
    HMENU shownChild = CreatePopupMenu();
    AppendMenuW(shownChild,MF_STRING,25002,L"Nested command");
    HMENU shown = CreatePopupMenu();
    AppendMenuW(shown,MF_POPUP,reinterpret_cast<UINT_PTR>(shownChild),L"Nested");
    MENUITEMINFOW shownItem{sizeof shownItem};
    shownItem.fMask = MIIM_STRING | MIIM_SUBMENU;
    shownItem.dwTypeData = const_cast<wchar_t*>(L"Displayed submenu");
    shownItem.hSubMenu = shown;
    InsertMenuItemW(help,2,TRUE,&shownItem);
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(help),L"Help");
    SetMenu(main,bar);
    system_settings_ui::EnsureItem(app.get());
    const int count = GetMenuItemCount(help);
    system_settings_ui::PrepareHelpPopup(app.get(),help);
    Check(GetMenuState(help,system_settings_ui::kCenterCommand,MF_BYCOMMAND) != UINT(-1) &&
          GetMenuState(help,301,MF_BYCOMMAND) == UINT(-1) && GetMenuState(help,32000,MF_BYCOMMAND) == UINT(-1) &&
          GetMenuState(help,201,MF_BYCOMMAND) != UINT(-1) && GetMenuState(help,25001,MF_BYCOMMAND) != UINT(-1),
          "Help presents one settings entry and preserves About and third-party commands");
    Check(system_settings_ui::IsDisplayedHelpSubmenu(shown) &&
          system_settings_ui::IsDisplayedHelpSubmenu(shownChild) &&
          !system_settings_ui::IsDisplayedHelpSubmenu(help) &&
          !system_settings_ui::IsDisplayedHelpSubmenu(hardware) &&
          !system_settings_ui::IsDisplayedHelpSubmenu(nullptr),
          "only submenus still attached to the parked Help popup count as displayed");
    system_settings_ui::RestoreHelpPopup(help);
    Check(!system_settings_ui::IsDisplayedHelpSubmenu(shown),
          "restored Help popup no longer reports displayed submenus");
    Check(GetMenuItemCount(help) == count && (GetMenuState(help,301,MF_BYCOMMAND) & MF_CHECKED) &&
          GetSubMenu(help,1) == hardware, "native settings restore check state, order and exact submenu");
    HHOOK observer = SetWindowsHookExW(WH_CALLWNDPROCRET,InspectCenter,nullptr,GetCurrentThreadId());
    Check(observer != nullptr,"observe settings center initialization");
    Check(system_settings_ui::HandleCommand(app.get(),system_settings_ui::kCenterCommand),"open actual settings center");
    UnhookWindowsHookEx(observer);
    centerApp = nullptr;
    Check(centerVisits == 1 && outlineVisits == 2, "actual settings resource opened once and outline dialog exercised cancel + ok");
    Check(IsWindowEnabled(main) && !IsWindowVisible(main),"closing settings returns to hidden owner");
    SetMenu(main,nullptr);
    DestroyMenu(bar);
    DestroyWindow(main);
}
}
