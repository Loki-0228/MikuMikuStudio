#include "mikumikustudio/nvidia_antialias_menu.hpp"
#include "mikumikustudio/nvidia_antialias_fix.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "nvidia_antialias_uninstall_dialog.hpp"
#include <cwchar>
#include <iterator>
#include <string>

namespace mikumikustudio::nvidia_antialias_menu {
namespace {
constexpr ULONG_PTR kOwnedPluginsMenuData = 0x4E564141504C5547ULL; // "NVAAPLUG"
constexpr ULONG_PTR kOwnedSeparatorData = 0x4E56414153455031ULL;   // "NVAASEP1"

const wchar_t* PluginsMenuLabel(int language) noexcept {
    return language == 2 ? L"插件 (&P)"
        : language == 1 ? L"Plugins (&P)"
        : L"プラグイン (&P)";
}

bool IsPluginsMenuTitle(const wchar_t* text) noexcept {
    if (!text) return false;
    return wcscmp(text, L"插件 (&P)") == 0 ||
        wcscmp(text, L"Plugins (&P)") == 0 ||
        wcscmp(text, L"プラグイン (&P)") == 0;
}

HMENU MenuBar(MMDApp* app) noexcept {
    return app->FullscreenMode() ? app->state.savedMenu : GetMenu(app->MainWindow());
}

void RemoveEntries(HMENU menu) {
    if (!menu) return;
    if (GetMenuState(menu, kInstallCommand, MF_BYCOMMAND) != UINT(-1))
        DeleteMenu(menu, kInstallCommand, MF_BYCOMMAND);
    if (GetMenuState(menu, kUninstallCommand, MF_BYCOMMAND) != UINT(-1))
        DeleteMenu(menu, kUninstallCommand, MF_BYCOMMAND);
    for (int i = GetMenuItemCount(menu) - 1; i >= 0; --i) {
        MENUITEMINFOW item{sizeof(item)};
        item.fMask = MIIM_FTYPE | MIIM_DATA;
        if (GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &item) &&
            (item.fType & MFT_SEPARATOR) &&
            item.dwItemData == kOwnedSeparatorData) {
            DeleteMenu(menu, static_cast<UINT>(i), MF_BYPOSITION);
        }
    }
}

int FindOwnedPluginsMenu(HMENU bar) noexcept {
    if (!bar) return -1;
    for (int i = 0, n = GetMenuItemCount(bar); i < n; ++i) {
        MENUITEMINFOW item{sizeof(item)};
        item.fMask = MIIM_DATA | MIIM_SUBMENU;
        if (GetMenuItemInfoW(bar, static_cast<UINT>(i), TRUE, &item) &&
            item.hSubMenu && item.dwItemData == kOwnedPluginsMenuData) {
            return i;
        }
    }
    return -1;
}

HMENU FindNativePluginsMenu(HMENU bar) noexcept {
    if (!bar) return nullptr;
    for (int i = 0, n = GetMenuItemCount(bar); i < n; ++i) {
        wchar_t label[64]{};
        MENUITEMINFOW item{sizeof(item)};
        item.fMask = MIIM_SUBMENU | MIIM_DATA | MIIM_STRING;
        item.dwTypeData = label;
        item.cch = static_cast<UINT>(std::size(label));
        if (GetMenuItemInfoW(bar, static_cast<UINT>(i), TRUE, &item) &&
            item.hSubMenu && item.dwItemData != kOwnedPluginsMenuData &&
            IsPluginsMenuTitle(label)) {
            return item.hSubMenu;
        }
    }
    return nullptr;
}

void RemoveOwnedPluginsMenu(MMDApp* app, HMENU bar, bool& barChanged) {
    const int ownedPos = FindOwnedPluginsMenu(bar);
    if (ownedPos < 0) return;
    const HMENU ownedPopup = GetSubMenu(bar, ownedPos);
    RemoveEntries(ownedPopup);
    if (!ownedPopup || GetMenuItemCount(ownedPopup) == 0) {
        RemoveMenu(bar, static_cast<UINT>(ownedPos), MF_BYPOSITION);
        if (ownedPopup) DestroyMenu(ownedPopup);
        barChanged = true;
    }
    (void)app;
}

HMENU EnsurePluginsMenu(MMDApp* app, HMENU bar, bool offerInstall, bool& barChanged) {
    if (!bar) return nullptr;
    HMENU nativePlugins = FindNativePluginsMenu(bar);
    if (nativePlugins) {
        RemoveOwnedPluginsMenu(app, bar, barChanged);
        return nativePlugins;
    }
    const int ownedPos = FindOwnedPluginsMenu(bar);
    if (!offerInstall) {
        RemoveOwnedPluginsMenu(app, bar, barChanged);
        return nullptr;
    }
    if (ownedPos >= 0) {
        const wchar_t* desired = PluginsMenuLabel(app->EnglishUI());
        wchar_t current[64]{};
        MENUITEMINFOW readItem{sizeof(readItem)};
        readItem.fMask = MIIM_STRING;
        readItem.dwTypeData = current;
        readItem.cch = static_cast<UINT>(std::size(current));
        if (!GetMenuItemInfoW(bar, static_cast<UINT>(ownedPos), TRUE, &readItem) ||
            wcscmp(current, desired) != 0) {
            MENUITEMINFOW item{sizeof(item)};
            item.fMask = MIIM_STRING;
            item.dwTypeData = const_cast<wchar_t*>(desired);
            SetMenuItemInfoW(bar, static_cast<UINT>(ownedPos), TRUE, &item);
            barChanged = true;
        }
        return GetSubMenu(bar, ownedPos);
    }
    HMENU created = CreatePopupMenu();
    if (!created) return nullptr;
    UINT insertAt = static_cast<UINT>(GetMenuItemCount(bar));
    for (UINT i = 0; i < insertAt; ++i) {
        MENUITEMINFOW existing{sizeof(existing)};
        existing.fMask = MIIM_FTYPE;
        if (GetMenuItemInfoW(bar, i, TRUE, &existing) && (existing.fType & MFT_RIGHTJUSTIFY)) {
            insertAt = i;
            break;
        }
    }
    MENUITEMINFOW item{sizeof(item)};
    item.fMask = MIIM_SUBMENU | MIIM_STRING | MIIM_DATA;
    item.hSubMenu = created;
    item.dwTypeData = const_cast<wchar_t*>(PluginsMenuLabel(app->EnglishUI()));
    item.dwItemData = kOwnedPluginsMenuData;
    if (!InsertMenuItemW(bar, insertAt, TRUE, &item)) {
        DestroyMenu(created);
        return nullptr;
    }
    barChanged = true;
    return created;
}

const wchar_t* InstallLabel(int language, bool installed) {
    if (!installed)
        return language == 2 ? L"安装 NVIDIA 双面绘制补丁…"
            : language == 1 ? L"Install NVIDIA double-sided rendering fix…"
            : L"NVIDIA 両面描画の修正をインストール…";
    return language == 2 ? L"重新安装 NVIDIA 双面绘制补丁…"
        : language == 1 ? L"Reinstall NVIDIA double-sided rendering fix…"
        : L"NVIDIA 両面描画の修正を再インストール…";
}

const wchar_t* UninstallLabel(int language) {
    return language == 2 ? L"卸载 NVIDIA 双面绘制补丁…"
        : language == 1 ? L"Uninstall NVIDIA double-sided rendering fix…"
        : L"NVIDIA 両面描画の修正をアンインストール…";
}

void AppendOwnedSeparator(HMENU menu) {
    MENUITEMINFOW sep{sizeof(sep)};
    sep.fMask = MIIM_FTYPE | MIIM_DATA;
    sep.fType = MFT_SEPARATOR;
    sep.dwItemData = kOwnedSeparatorData;
    InsertMenuItemW(menu, static_cast<UINT>(GetMenuItemCount(menu)), TRUE, &sep);
}

void Refresh(MMDApp* app) {
    const HMENU bar = MenuBar(app);
    if (!bar) return;
    const bool offerInstall = nvidia_antialias_fix::ShouldOfferInstall();
    bool barChanged = false;
    const HMENU plugins = EnsurePluginsMenu(app, bar, offerInstall, barChanged);
    if (plugins) {
        if (offerInstall) {
            bool installed = false;
            std::wstring error;
            // An unreadable state keeps the install command visible. Running it reports
            // the same driver error instead of leaving the user without an entry.
            nvidia_antialias_fix::QueryInstalled(installed, error, app->EnglishUI());
            const wchar_t* installLabel = InstallLabel(app->EnglishUI(), installed);
            const wchar_t* uninstallLabel = UninstallLabel(app->EnglishUI());
            auto matchesText = [&](UINT commandId, const wchar_t* expected) {
                wchar_t current[128]{};
                MENUITEMINFOW readItem{sizeof(readItem)};
                readItem.fMask = MIIM_STRING;
                readItem.dwTypeData = current;
                readItem.cch = static_cast<UINT>(std::size(current));
                return GetMenuItemInfoW(plugins, commandId, FALSE, &readItem) &&
                    wcscmp(current, expected) == 0;
            };
            const bool hasInstall = matchesText(kInstallCommand, installLabel);
            const bool hasUninstall = GetMenuState(plugins, kUninstallCommand, MF_BYCOMMAND) != UINT(-1);
            const bool uninstallMatches = installed ? (hasUninstall && matchesText(kUninstallCommand, uninstallLabel)) : !hasUninstall;
            if (!hasInstall || !uninstallMatches) {
                // Rebuild both entries so labels follow the language and installed state.
                RemoveEntries(plugins);
                if (GetMenuItemCount(plugins) > 0) AppendOwnedSeparator(plugins);
                AppendMenuW(plugins, MF_STRING, kInstallCommand, installLabel);
                // The fix is bound to this executable path, so an installed program still
                // needs an explicit way to reapply the setting after replacing its EXE.
                if (installed)
                    AppendMenuW(plugins, MF_STRING, kUninstallCommand, uninstallLabel);
            }
        } else {
            RemoveEntries(plugins);
        }
    }
    if (barChanged && !app->FullscreenMode())
        DrawMenuBar(app->MainWindow());
}

std::wstring ResultText(int language, bool uninstall, bool wasInstalled) {
    if (uninstall)
        return language == 2
            ? L"NVIDIA 双面绘制补丁已卸载。下次启动 MMS 时生效。保留 plugins\\MMSNvidiaAAFix.dll 可通过插件菜单重新安装。"
            : language == 1
            ? L"The NVIDIA double-sided rendering fix has been uninstalled. The change takes effect the next time MMS starts. Keep plugins\\MMSNvidiaAAFix.dll to reinstall it from Plugins."
            : L"NVIDIA 両面描画の修正をアンインストールしました。次回の MMS 起動時に反映されます。plugins\\MMSNvidiaAAFix.dll を残しておくと、プラグインから再インストールできます。";
    if (!wasInstalled)
        return language == 2
            ? L"NVIDIA 双面绘制修复已安装，下次启动 MMS 时生效。\n该设置只作用于当前目录的 MikuMikuDance.exe；换用其他目录的程序时，需要在那个目录重新安装。\n保留 plugins\\MMSNvidiaAAFix.dll 才能继续使用插件菜单中的安装和卸载。"
            : language == 1
            ? L"The NVIDIA double-sided rendering fix is installed. It takes effect the next time MMS starts.\nThe setting applies only to MikuMikuDance.exe in this folder; a copy in another folder needs its own installation.\nKeep plugins\\MMSNvidiaAAFix.dll to keep the install and uninstall commands available."
            : L"NVIDIA 両面描画の修正をインストールしました。次回の MMS 起動時に反映されます。\nこの設定はこのフォルダーの MikuMikuDance.exe にだけ適用されます。別のフォルダーのプログラムには、そのフォルダーでもう一度インストールしてください。\nインストールとアンインストールの項目を残すには plugins\\MMSNvidiaAAFix.dll を保持してください。";
    return language == 2
        ? L"NVIDIA 双面绘制修复已重新应用，下次启动 MMS 时生效。\n如果仍出现白边，请确认「显示 → 抗锯齿」使用 MMD 原始（MSAA），并确认运行的是当前目录的 MikuMikuDance.exe。"
        : language == 1
        ? L"The NVIDIA double-sided rendering fix has been reapplied. It takes effect the next time MMS starts.\nIf white edges remain, make sure Display > Anti-aliasing uses MMD original (MSAA) and that you are running this folder's MikuMikuDance.exe."
        : L"NVIDIA 両面描画の修正を再適用しました。次回の MMS 起動時に反映されます。\n白い縁が残る場合は、「表示 → アンチエイリアス」が MMD 標準（MSAA）になっていることと、このフォルダーの MikuMikuDance.exe を実行していることを確認してください。";
}
}

void RefreshMenu(MMDApp* app) {
    if (build_profile::original || !app || !app->MainWindow()) return;
    Refresh(app);
}

bool HandleMessage(MMDApp* app, UINT message, WPARAM wp, LPARAM lp) {
    if (build_profile::original || !app || !app->MainWindow()) return false;
    if (message == WM_COMMAND && HIWORD(wp) == 0 && lp == 0 &&
        (LOWORD(wp) == kInstallCommand || LOWORD(wp) == kUninstallCommand)) {
        const bool uninstall = LOWORD(wp) == kUninstallCommand;
        std::wstring error;
        bool wasInstalled = false;
        if (!nvidia_antialias_fix::QueryInstalled(wasInstalled, error, app->EnglishUI())) {
            MessageBoxW(app->MainWindow(), error.c_str(), L"NVIDIA", MB_OK | MB_ICONWARNING);
            return true;
        }
        if (uninstall) {
            if (!wasInstalled) {
                Refresh(app);
                return true;
            }
            if (!uninstall_dialog::Confirm(app->MainWindow(), app->EnglishUI())) return true;
        }
        const bool completed = uninstall
            ? nvidia_antialias_fix::UninstallForCurrentExecutable(app->MainWindow(), error, app->EnglishUI())
            : nvidia_antialias_fix::InstallForCurrentExecutable(app->MainWindow(), error, app->EnglishUI());
        Refresh(app);
        if (completed) {
            std::wstring text = ResultText(app->EnglishUI(), uninstall, wasInstalled);
            if (!error.empty()) text += L"\n\n" + error;
            MessageBoxW(app->MainWindow(), text.c_str(), L"NVIDIA",
                MB_OK | (error.empty() ? MB_ICONINFORMATION : MB_ICONWARNING));
        } else if (!error.empty()) {
            MessageBoxW(app->MainWindow(), error.c_str(), L"NVIDIA", MB_OK | MB_ICONERROR);
        }
        return true;
    }
    return false;
}
}
