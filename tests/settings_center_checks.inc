#include "mikumikustudio/viewport_corner_settings.hpp"
namespace {
int centerVisits = 0;
LRESULT CALLBACK InspectCenter(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0) {
        auto* message = reinterpret_cast<CWPRETSTRUCT*>(lp);
        if (message->message == WM_INITDIALOG && GetDlgItem(message->hwnd, 601)) {
            ++centerVisits;
            HWND dialog = message->hwnd;
            HWND nav = GetDlgItem(dialog, 601);
            Check(SendMessageW(nav, LB_GETCOUNT, 0, 0) == 5, "settings center has five keyboard-navigable categories");
            for (int page : {1, 2, 3, 4}) {
                SendMessageW(nav, LB_SETCURSEL, page, 0);
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(601, LBN_SELCHANGE), reinterpret_cast<LPARAM>(nav));
                wchar_t caption[128]{};
                GetDlgItemTextW(dialog, 620, caption, _countof(caption));
                if (page == 1) Check(wcsstr(caption,L"opacity") != nullptr, "viewport includes guide opacity");
                if (page == 1) {
                    const HWND pole = GetDlgItem(dialog,621);
                    Check(IsDlgButtonChecked(dialog,621) == BST_UNCHECKED && !viewport_corner_settings::LegIkPoleEnabled(),
                          "IK poles default to off");
                    SendMessageW(pole,BM_CLICK,0,0);
                    Check(IsDlgButtonChecked(dialog,621) == BST_CHECKED && viewport_corner_settings::LegIkPoleEnabled() &&
                          Section("viewport").At("legIkPoleEnabled").text == "true", "explicit opt-in persists immediately");
                    viewport_corner_settings::Reload();
                    Check(viewport_corner_settings::LegIkPoleEnabled(), "explicit opt-in survives settings reload");
                    SendMessageW(pole,BM_CLICK,0,0);
                    Check(!viewport_corner_settings::LegIkPoleEnabled(), "disable IK poles through settings");
                }
                if (page == 2) Check(wcsstr(caption,L"Processors") != nullptr, "hardware retains the processor submenu");
                if (page == 3) {
                    Check(GetDlgItem(dialog,622) && wcsstr(caption,L"shortcuts"), "shortcuts has edit, import and export buttons");
                    const HWND catalog = GetDlgItem(dialog, 60012);
                    Check(catalog != nullptr, "shortcuts page lists the complete catalog");
                    const LRESULT count = SendMessageW(catalog, LB_GETCOUNT, 0, 0);
                    Check(count == static_cast<LRESULT>(2 + shortcut_settings::EditableActions().size() + 1 +
                                                       shortcut_settings::FixedShortcuts().size()),
                          "catalog lists every editable and fixed shortcut");
                    bool hasUndo = false, hasEditableHeader = false;
                    for (LRESULT row = 0; row < count; ++row) {
                        wchar_t text[512]{};
                        SendMessageW(catalog, LB_GETTEXT, row, reinterpret_cast<LPARAM>(text));
                        if (row == 0 && wcsstr(text, L"Editable")) hasEditableHeader = true;
                        if (wcsstr(text, L"Ctrl+Z")) hasUndo = true;
                    }
                    Check(hasEditableHeader && hasUndo, "catalog separates editable rows and names the fixed undo chord");
                }
                if (page == 4) Check(GetDlgItem(dialog,621) && wcsstr(caption,L"Import all"), "all-settings transfer has both buttons");
            }
            PostMessageW(dialog, WM_CLOSE, 0, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
void SettingsCenterChecks() {
    auto app = std::make_unique<MMDApp>();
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
    AppendMenuW(bar,MF_POPUP,reinterpret_cast<UINT_PTR>(help),L"Help");
    SetMenu(main,bar);
    system_settings_ui::EnsureItem(app.get());
    const int count = GetMenuItemCount(help);
    system_settings_ui::PrepareHelpPopup(app.get(),help);
    Check(GetMenuState(help,system_settings_ui::kCenterCommand,MF_BYCOMMAND) != UINT(-1) &&
          GetMenuState(help,301,MF_BYCOMMAND) == UINT(-1) && GetMenuState(help,32000,MF_BYCOMMAND) == UINT(-1) &&
          GetMenuState(help,201,MF_BYCOMMAND) != UINT(-1) && GetMenuState(help,25001,MF_BYCOMMAND) != UINT(-1),
          "Help presents one settings entry and preserves About and third-party commands");
    system_settings_ui::RestoreHelpPopup(help);
    Check(GetMenuItemCount(help) == count && (GetMenuState(help,301,MF_BYCOMMAND) & MF_CHECKED) &&
          GetSubMenu(help,1) == hardware, "native settings restore check state, order and exact submenu");
    HHOOK observer = SetWindowsHookExW(WH_CALLWNDPROCRET,InspectCenter,nullptr,GetCurrentThreadId());
    Check(observer != nullptr,"observe settings center initialization");
    Check(system_settings_ui::HandleCommand(app.get(),system_settings_ui::kCenterCommand),"open actual settings center");
    UnhookWindowsHookEx(observer);
    Check(centerVisits == 1, "actual settings resource opened once");
    Check(IsWindowEnabled(main) && !IsWindowVisible(main),"closing settings returns to hidden owner");
    SetMenu(main,nullptr);
    DestroyMenu(bar);
    DestroyWindow(main);
}
}
