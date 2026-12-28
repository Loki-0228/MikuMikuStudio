#include <commctrl.h>
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/nvidia_antialias_menu.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "../src/plugins/localization_service.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
namespace {
int centerVisits = 0;
MMDApp* centerApp = nullptr;
LRESULT CALLBACK InspectCenter(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0) {
        auto* message = reinterpret_cast<CWPRETSTRUCT*>(lp);
        if (message->message == WM_INITDIALOG && GetDlgItem(message->hwnd, 601)) {
            ++centerVisits;
            HWND dialog = message->hwnd;
            HWND nav = GetDlgItem(dialog, 601);
            Check(SendMessageW(nav, LB_GETCOUNT, 0, 0) == 5, "settings center has five first-level pages");
            Check(GetDlgItem(dialog, 60013) == nullptr, "redesigned settings center has no redundant second-level column");
            const auto selectPage = [&](int page) {
                SendMessageW(nav, LB_SETCURSEL, page, 0);
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(601, LBN_SELCHANGE), reinterpret_cast<LPARAM>(nav));
            };
            const auto row = [&](int id, wchar_t* text) { GetDlgItemTextW(dialog, id, text, 128); };
            wchar_t text[128]{};
            if (centerVisits == 1) {
                Check(SendMessageW(nav, LB_GETCURSEL, 0, 0) == 0, "initial open starts on General & Interface");
                row(602, text);
                Check(wcsstr(text, L"General") != nullptr, "page header displays current page title");
                Check(GetDlgItem(dialog, 606) == nullptr, "footer persistence hint is removed");
                auto& languages = plugins::GlobalLocalizationService();
                plugins::LocalizationService::Client listener{&languages, "test.settings.listener"};
                auto events = languages.Api(listener);
                unsigned changes = 0;
                MmsHandle subscription = 0;
                Check(events.subscribeLanguageChanged(events.context, [](void* p, MmsString) {
                    ++*static_cast<unsigned*>(p);
                }, &changes, &subscription) == MMS_OK, "observe actual language changes");
                const auto selectLanguage = [&](const wchar_t* label, const char* code) {
                    const auto expectedChanges = changes + unsigned(languages.CurrentLanguage() != code);
                    HWND combo = GetDlgItem(dialog, 620);
                    const LRESULT index = SendMessageW(combo, CB_FINDSTRINGEXACT, -1, reinterpret_cast<LPARAM>(label));
                    Check(index != CB_ERR, "the language list contains the registered display name");
                    SendMessageW(combo, CB_SETCURSEL, index, 0);
                    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(620, CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
                    Check(changes == expectedChanges && languages.CurrentLanguage() == code &&
                          centerApp->EnglishUI() == plugins::LocalizationService::LegacyUiByteForCode(code),
                          "settings selects the requested code without cycling through intermediate languages");
                    row(620, text);
                    Check(!wcscmp(text, label), "rebuilding General retains the selected language, including plugin languages");
                };
                row(621, text);
                Check(wcsstr(text, L"Language Packs") != nullptr, "general page exposes built-in language pack reload button");
                row(622, text);
                Check(wcsstr(text, L"Export Language Template") != nullptr, "general page exposes built-in language template export button");
                const HWND prevDir = GetDlgItem(dialog, 623);
                Check(prevDir != nullptr, "general page keeps the previous-directory row");
                row(623, text);
                Check(wcsstr(text, L"Previous directory") != nullptr && wcsstr(text, L"✓") == nullptr,
                      "toggleable menu setting renders without fake checkmark prefix");
                Check((GetWindowLongW(prevDir, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX &&
                      IsDlgButtonChecked(dialog, 623) == BST_CHECKED,
                      "toggleable menu setting renders as a checked native checkbox");

                selectPage(1);
                row(602, text);
                Check(wcsstr(text, L"Viewport") != nullptr, "viewport page updates header title");
                row(620, text);
                Check(wcsstr(text, L"opacity") != nullptr, "viewport guides section keeps the axis guide opacity row");
                const HWND pole = GetDlgItem(dialog, 621);
                Check(pole != nullptr, "bone & pose editing section has the IK pole checkbox");
                Check(IsDlgButtonChecked(dialog, 621) == BST_UNCHECKED && !viewport_corner_settings::LegIkPoleEnabled(),
                      "IK poles default to off");
                SendMessageW(pole, BM_CLICK, 0, 0);
                Check(IsDlgButtonChecked(dialog, 621) == BST_CHECKED && viewport_corner_settings::LegIkPoleEnabled() &&
                          Section("viewport").At("legIkPoleEnabled").text == "true", "explicit opt-in persists immediately");
                viewport_corner_settings::Reload();
                Check(viewport_corner_settings::LegIkPoleEnabled(), "explicit opt-in survives settings reload");
                SendMessageW(pole, BM_CLICK, 0, 0);
                Check(!viewport_corner_settings::LegIkPoleEnabled(), "disable IK poles through settings");

                selectPage(2);
                row(620, text);
                Check(wcsstr(text, L"Processors") != nullptr, "rendering page retains the processor submenu");
                row(621, text);
                const HWND silHull = GetDlgItem(dialog, 621);
                Check(silHull && (GetWindowLongW(silHull, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX &&
                      wcscmp(text, L"Fit outlines") == 0, "rendering page has the inline fit outlines switch");
                Check(!GetDlgItem(dialog, 622), "rendering page removes vector outlines and does not duplicate NVIDIA commands");
                Check(IsDlgButtonChecked(dialog, 621) == BST_UNCHECKED && !centerApp->antialiasing.silhouetteHullEnabled,
                      "original MMD outlines are the default");
                SendMessageW(silHull, BM_CLICK, 0, 0);
                Check(IsDlgButtonChecked(dialog, 621) == BST_CHECKED &&
                      centerApp->antialiasing.silhouetteHullEnabled &&
                      Section("outlineHull").At("mode").UInt() == 0 &&
                      Section("outlineHull").At("silhouetteHull").text == "true",
                      "enabling silhouette hull saves setting");
                selectPage(1);
                selectPage(2);
                Check(IsDlgButtonChecked(dialog, 621) == BST_CHECKED,
                      "the rendering page restores the saved silhouette hull switch");
                SendMessageW(GetDlgItem(dialog, 621), BM_CLICK, 0, 0);
                Check(IsDlgButtonChecked(dialog, 621) == BST_UNCHECKED && !centerApp->antialiasing.silhouetteHullEnabled &&
                      Section("outlineHull").At("mode").UInt() == 0 &&
                      Section("outlineHull").At("silhouetteHull").text == "false",
                      "clearing Fit outlines restores original MMD outlines");

                selectPage(4);
                row(620, text);
                Check(wcsstr(text, L"Undo history") != nullptr, "backup page starts with the undo/history row");
                row(621, text);
                Check(wcsstr(text, L"Cache") != nullptr, "backup page includes the cache manager button");
                row(622, text);
                Check(wcsstr(text, L"Import all") != nullptr, "backup page has the import all settings button");
                row(623, text);
                Check(wcsstr(text, L"Export all") != nullptr, "backup page has the export all settings button");

                // Leave on Keyboard Shortcuts (page 3) before closing to verify reopen persistence.
                selectPage(3);
                row(620, text);
                Check(wcsstr(text, L"Configure shortcuts") != nullptr, "shortcut page keeps the edit button");
                row(621, text);
                Check(wcsstr(text, L"Import shortcuts") != nullptr, "shortcut page shows the import button inline");
                row(622, text);
                Check(wcsstr(text, L"Export shortcuts") != nullptr, "shortcut page shows the export button inline");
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
                selectPage(0);
                selectLanguage(L"简体中文", "zh-CN");
                row(602, text);
                Check(wcsstr(text, L"常规") != nullptr, "the open settings page switches to Chinese immediately");
                selectLanguage(L"日本語", "ja");
                selectLanguage(L"Français", "fr");
                selectLanguage(L"Français", "fr");
                selectLanguage(L"English", "en");
                Check(events.unsubscribeLanguageChanged(events.context, subscription) == MMS_OK,
                      "stop observing language changes");
                selectPage(3);
                PostMessageW(dialog, WM_CLOSE, 0, 0);
            } else {
                Check(SendMessageW(nav, LB_GETCURSEL, 0, 0) == 3,
                      "reopening settings after closing restores the last active page");
                row(602, text);
                Check(wcsstr(text, L"Keyboard") != nullptr, "reopened header matches remembered page");
                Check(GetDlgItem(dialog, 60012) != nullptr, "reopened shortcuts page renders its catalog immediately");
                PostMessageW(dialog, WM_CLOSE, 0, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
void SettingsCenterChecks() {
    auto app = std::make_unique<MMDApp>();
    centerApp = app.get();
    app->EnglishUI() = 1;
    app->CameraMode() = 1;
    auto renderer = std::make_unique<D3DRenderer>();
    renderer->viewScale = 1.f;
    app->Renderer() = renderer.get();
    auto& languages = plugins::GlobalLocalizationService();
    plugins::LocalizationService::Client client{&languages, "test.settings"};
    auto api = languages.Api(client);
    MmsLanguageDescV1 french{};
    french.h = plugins::Header<MmsLanguageDescV1>();
    french.code = {"fr", 2};
    french.displayName = {u8"Français", sizeof(u8"Français") - 1};
    MmsHandle frenchHandle = 0;
    Check(api.registerLanguage(api.context, &french, &frenchHandle) == MMS_OK, "register settings test language");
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
    AppendMenuW(help,MF_STRING,nvidia_antialias_menu::kInstallCommand,L"Reinstall NVIDIA fix");
    AppendMenuW(help,MF_STRING,nvidia_antialias_menu::kUninstallCommand,L"Uninstall NVIDIA fix");
    AppendMenuW(help,MF_STRING,201,L"About");
    AppendMenuW(help,MF_STRING,25001,L"Plugin command");
    AppendMenuW(help,MF_STRING,260,L"日本語");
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
    Check(GetMenuState(help,nvidia_antialias_menu::kInstallCommand,MF_BYCOMMAND) != UINT(-1) &&
          GetMenuState(help,nvidia_antialias_menu::kUninstallCommand,MF_BYCOMMAND) != UINT(-1),
          "NVIDIA commands stay visible alongside other plugin entries while Help is open");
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
    Check(system_settings_ui::HandleCommand(app.get(),system_settings_ui::kCenterCommand),"reopen settings center on remembered page");
    UnhookWindowsHookEx(observer);
    Check(api.unregisterLanguage(api.context, frenchHandle) == MMS_OK, "unregister settings test language");
    centerApp = nullptr;
    app->Renderer() = nullptr;
    Check(centerVisits == 2, "actual settings resource reopened on the remembered page");
    Check(IsWindowEnabled(main) && !IsWindowVisible(main),"closing settings returns to hidden owner");
    SetMenu(main,nullptr);
    DestroyMenu(bar);
    DestroyWindow(main);
}
}
