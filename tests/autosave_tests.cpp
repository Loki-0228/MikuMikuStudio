#include "mikumikustudio/background_save.hpp"
// Explicit hidden production test: no windows are shown or activated.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/adaptive_shadow.hpp"
#include "../src/app/settings_json.hpp"
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "mikumikustudio/recent_projects.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/ui_scale.hpp"
#include "../src/window/autosave_dialog.hpp"
#include "../src/plugins/project_storage.hpp"
#include <MinHook.h>
#include <aclapi.h>
#include <commctrl.h>
#include <filesystem>
#include <fstream>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <algorithm>
#include <map>
#include <vector>

// Affect only this test thread, and only while an explicit failure probe runs.
// The production path still performs its real std::filesystem/string work.
namespace autosave_allocation_fault {
thread_local bool enabled = false;
thread_local unsigned failures = 0;
void* Allocate(std::size_t bytes) {
    if (enabled) { ++failures; throw std::bad_alloc(); }
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
}
void* operator new(std::size_t bytes) { return autosave_allocation_fault::Allocate(bytes); }
void* operator new[](std::size_t bytes) { return autosave_allocation_fault::Allocate(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace mikumikustudio;
namespace fs = std::filesystem;
namespace as = mikumikustudio::autosave;
namespace {
unsigned checks = 0, warnings = 0;
bool expectedWarning = false, crashChild = false;
bool expectPermissionSaveError = false;
unsigned permissionSaveErrors = 0;
bool expectedFullWarning = false;
bool failFullWarningCreation = false;
unsigned failedFullWarnings = 0;
unsigned fullWarnings = 0;
std::wstring fullWarningText;
fs::path root, crashDirectory;
void Check(bool good, const char* reason) {
    ++checks;
    if (!good) { std::printf("FAIL %s\n", reason); std::exit(1); }
}
template<class Operation>
void FailNextAllocation(Operation operation, const char* reason) {
    const auto before = autosave_allocation_fault::failures;
    bool escaped = false;
    autosave_allocation_fault::enabled = true;
    try { operation(); } catch (...) { escaped = true; }
    autosave_allocation_fault::enabled = false;
    Check(autosave_allocation_fault::failures > before, "failure probe reached a real C++ allocation");
    Check(!escaped, reason);
}
std::string Bytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}
#if !MMD_ORIGINAL_PROFILE
plugins::PluginProject expectedPluginProject;
std::string manualPluginBytes;
void CheckPluginData(const fs::path& path) {
    Check(fs::exists(plugins::PluginSidecar(path)), "backup includes its plugin sidecar");
    const auto restored = plugins::ReadPluginProject(path);
    Check(restored.projectId == expectedPluginProject.projectId &&
        restored.records.size() == expectedPluginProject.records.size(),
        "backup pair passes hash validation and preserves plugin project identity");
    for (const auto& [id, expected] : expectedPluginProject.records) {
        const auto found = restored.records.find(id);
        Check(found != restored.records.end() && found->second.schema == expected.schema &&
            found->second.bytes == expected.bytes, "backup preserves every plugin schema and binary payload");
    }
}
void SeedPluginData(MMDApp* app, const fs::path& manual) {
    // Missing plugins must retain their data too. Use the production pair writer
    // and loader, with no test DLL or serializer replacing the live save path.
    auto data = plugins::ReadPluginProject(manual);
    data.records.emplace("test.autosave.binary", plugins::StoredData{17, {0, 1, 128, 255, 0, 42}});
    data.records.emplace("test.autosave.empty", plugins::StoredData{23, {}});
    const fs::path staged(manual.native() + L".seed.tmp");
    Check(fs::copy_file(manual, staged), "stage original PMM for plugin data fixture");
    plugins::PublishProjectPair(manual, staged, data, false);
    Check(fs::remove(staged), "remove completed plugin fixture staging file");
    expectedPluginProject = std::move(data);
    manualPluginBytes = Bytes(plugins::PluginSidecar(manual));
    LoadSceneFile();
    Check(app->CurrentFrame() == 11, "plugin fixture loads through the production project reader");
    CheckPluginData(manual);
}
void CheckManualPluginData() {
    Check(Bytes(plugins::PluginSidecar(root / L"工程原稿.pmm")) == manualPluginBytes,
        "automatic copies never rewrite the manual project's plugin sidecar");
}
void CheckRestoredPluginData(MMDApp* app) {
    static unsigned sequence = 0;
    const auto copy = root / (L"restored-plugin-data-" + std::to_wstring(++sequence) + L".pmm");
    Check(SaveSceneCopy(app, copy.c_str()), "save a copy of the restored live plugin project");
    CheckPluginData(copy);
    CheckManualPluginData();
}
#else
void CheckPluginData(const fs::path&) {}
void SeedPluginData(MMDApp*, const fs::path&) {}
void CheckManualPluginData() {}
void CheckRestoredPluginData(MMDApp*) {}
#endif
thread_local bool inSimulatedCallback = false;
decltype(&plugins::InCallback) originalInCallback = nullptr;
bool CallbackProbe() { return inSimulatedCallback || originalInCallback(); }

bool NoCrashBackup() {
    return !fs::exists(crashDirectory) || as::Backups(crashDirectory).empty();
}

void CheckCrashRecovery() {
    Check(GetWindowThreadProcessId(g_Block->MainWindow(), nullptr) == GetCurrentThreadId(),
          "only the UI thread verifies and restores the crash pair");
    const auto backups = as::Backups(crashDirectory);
    Check(backups.size() == 1 && backups[0].filename().wstring().find(L"_crash.pmm") != std::wstring::npos,
          "one owned crash backup is published");
    Check(Bytes(root / L"工程原稿.pmm") == Bytes(root / L"original-before-crash.bin"), "crash preserved manual project bytes");
    CheckPluginData(backups[0]);
    CheckManualPluginData();
    Check(fs::path(as::Current().directory) == crashDirectory || as::Backups(as::Current().directory).empty(),
          "crash backup ignores the periodic autosave folder override");
#if !MMD_ORIGINAL_PROFILE
    // Restore the actual pair and serialize it again to prove adoption.
    Check(LoadSceneFile(backups[0].c_str()) && g_Block->CurrentFrame() == 222 && g_Block->CameraDistance() == -77,
          "crash recovery restores the last safe frame and camera");
    Check(g_Block->ModelSlot(0) && mdl::Mdl(g_Block->ModelSlot(0))->boneKeys[0].position[0] == 2.25f &&
          mdl::Mdl(g_Block->ModelSlot(0))->boneTable[0].trans[0] == 3.5f,
          "crash recovery restores both the keyframe and unregistered pose");
    CheckRestoredPluginData(g_Block);
#endif
}

int WINAPI MessageW(HWND owner, LPCWSTR text, LPCWSTR title, UINT flags) {
    if (expectPermissionSaveError) {
        Check(owner == g_Block->MainWindow() && title && !wcscmp(title, L"PMM") &&
            text && wcsstr(text, L"写入权限") && flags == (MB_OK | MB_ICONERROR),
            "manual save reports the actual destination failure");
        ++permissionSaveErrors;
        return IDOK;
    }
    if (crashChild && title && wcsstr(title, L"Fatal error")) {
        inSimulatedCallback = false;
        unsigned logs = 0;
        const auto logsFolder = crashDirectory.parent_path().parent_path() / L"cache" / L"logs";
        for (const auto& entry : fs::directory_iterator(logsFolder)) {
            if (entry.path().extension() != L".log") continue;
            const auto log = Bytes(entry.path());
            Check(entry.path().filename().wstring().find(L"error-") == 0 &&
                log.find("0xE1234567") != std::string::npos && log.find("crash_backup=") != std::string::npos &&
                log.find("CRASH_BACKUP saved") != std::string::npos, "persisted error log includes exception and backup result");
            Check(text && wcsstr(text, entry.path().c_str()), "fatal dialog identifies the saved error log");
            ++logs;
        }
        Check(logs == 1, "one timestamped error log saved in the installation log folder");
        CheckCrashRecovery();
        std::puts("PASS actual unhandled-exception recovery");
        // Only the disposable test child terminates; bypass the OS crash UI.
        TerminateProcess(GetCurrentProcess(), 0);
    }
    if (failFullWarningCreation) {
        Check(owner == g_Block->MainWindow() && title && flags == (MB_OK | MB_ICONWARNING) &&
            !wcscmp(title, as::Text(g_Block, L"备份文件夹已满", L"Backup folder is full",
                L"バックアップフォルダーがいっぱいです")), "failed window creation probe reached only the capacity warning");
        ++failedFullWarnings;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    if (expectedFullWarning) {
        ++fullWarnings;
        Check(fullWarnings == 1, "full warning appears at most once per process");
        Check(owner == g_Block->MainWindow(), "full warning belongs to the main window");
        Check(flags == (MB_OK | MB_ICONWARNING), "full warning is informational and does not change backup policy");
        const auto language = g_Block->EnglishUI();
        Check(title && std::wstring(title) == (language == 2 ? L"备份文件夹已满" : language == 0 ?
            L"バックアップフォルダーがいっぱいです" : L"Backup folder is full"), "full warning caption follows UI language");
        fullWarningText = text ? text : L"";
        as::Tick(g_Block, GetTickCount64());
        Check(fullWarnings == 1, "nested idle work does not repeat the modal warning");
        return IDOK;
    }
    if (expectedWarning) { ++warnings; return IDOK; }
    std::fwprintf(stderr, L"FAIL unexpected message: %ls\n", text); std::exit(2);
}
int WINAPI MessageA(HWND, LPCSTR text, LPCSTR, UINT) {
    std::printf("FAIL unexpected message: %s\n", text); std::exit(2);
}
BOOL WINAPI NoBeep(UINT) { return TRUE; }
decltype(&ShowWindow) originalShow;
BOOL WINAPI Hide(HWND window, int) { return originalShow(window, SW_HIDE); }
// Keep the editor hidden while exercising warnings that require a visible owner.
decltype(&IsWindowVisible) originalVisible = nullptr;
thread_local HWND visibleWarningOwner = nullptr;
BOOL WINAPI VisibleForWarning(HWND window) {
    if (visibleWarningOwner && window == visibleWarningOwner) return TRUE;
    return originalVisible(window);
}
LRESULT CALLBACK HideCreated(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND) reinterpret_cast<CBT_CREATEWND*>(lp)->lpcs->style &= ~WS_VISIBLE;
    if (code == HCBT_ACTIVATE) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}
HMENU Help(HWND hwnd) {
    HMENU bar = GetMenu(hwnd);
    for (int i = 0; i < GetMenuItemCount(bar); ++i) {
        const auto sub = GetSubMenu(bar, i);
        if (sub && GetMenuState(sub, 201, MF_BYCOMMAND) != UINT(-1)) return sub;
    }
    return nullptr;
}
void Configure(MMDApp* app, const as::Settings& value) {
    std::wstring error;
    Check(as::Configure(app, value, error), "persist autosave settings in isolated profile");
}
void SettingsCodecChecks() {
    const auto path = root / L"settings-codec.ini";
    for (bool enabled : {false, true}) for (bool keepPrevious : {false, true}) for (bool numbered : {false, true}) {
        as::Settings value; value.directory = crashDirectory.wstring();
        value.enabled = enabled; value.keepPrevious = keepPrevious; value.numberedManualVersions = numbered;
        Check(as::SaveSettings(path, value), "serialize independent periodic and previous-version preferences");
        const auto decoded = as::LoadSettings(path);
        Check(decoded.enabled == enabled && decoded.keepPrevious == keepPrevious && decoded.numberedManualVersions == numbered,
            "legacy override roundtrip preserves all eight periodic previous-version and numbered-save combinations");
    }
    { std::ofstream out(path); out << "[autosave]\nenabled=1\ndirectoryMode=executable\n"; }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    const auto old = as::LoadSettings(path);
    Check(old.enabled && !old.keepPrevious && !old.numberedManualVersions, "legacy settings without manual-version keys keep both disabled");
}
void CheckNoManualBackupVersions(const fs::path& directory) {
    for (const auto& entry : fs::directory_iterator(directory)) {
        const auto name = entry.path().filename().wstring(); const auto at = name.find(L".pmm");
        Check(at == std::wstring::npos || at + 4 == name.size() || name[at + 4] < L'0' || name[at + 4] > L'9',
            "automatic backup directory contains no manual numbered or repeated-one generations or their sidecars");
    }
}
pmm_extension::Document Extension(const fs::path& path, bool manual = false) {
    int fd = -1;
    Check(!_wsopen_s(&fd, path.c_str(), _O_BINARY | _O_RDONLY, _SH_DENYWR, 0), "read snapshot");
    pmm_extension::Document document; std::uint64_t size;
    const auto expected = manual && MMD_ORIGINAL_PROFILE ? pmm_extension::ReadResult::Absent :
        pmm_extension::ReadResult::Loaded;
    Check(pmm_extension::Read(fd, document, size) == expected,
        "backup has a valid extension; manual save follows the selected profile format");
    _close(fd); return document;
}
std::wstring Title(HWND window) { wchar_t text[512]{}; GetWindowTextW(window, text, 512); return text; }
#include "backup_dialog_checks.hpp"
int dialogAction = 0, effectProbe = -1;
INT_PTR CALLBACK Probe(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_INITDIALOG) return as::DialogProc(dialog, msg, wp, lp);
    as::DialogProc(dialog, msg, wp, lp);
    const auto* c = reinterpret_cast<as::DialogContext*>(lp);
    BackupDialogChecks(dialog, *c);
    if (!dialogAction && effectProbe < 0) CaptureBackupDialog(dialog, c->app->EnglishUI());
    Check(!IsWindowVisible(dialog), "settings dialog never becomes visible during test");
    Check(GetDlgItemInt(dialog, as::Interval, nullptr, FALSE) == c->value.intervalMinutes, "interval is displayed in minutes");
    Check((IsDlgButtonChecked(dialog, as::Enabled) == BST_CHECKED) == c->value.enabled, "enabled checkbox reflects saved setting");
    Check((IsDlgButtonChecked(dialog, as::KeepPrevious) == BST_CHECKED) == c->value.keepPrevious,
        "PMM1 checkbox reflects saved setting");
    const HWND numbered = GetDlgItem(dialog, as::NumberedManual);
    Check(numbered && (IsDlgButtonChecked(dialog, as::NumberedManual) == BST_CHECKED) == c->value.numberedManualVersions,
        "numbered manual-save checkbox exists and reflects its independent saved setting");
    RECT numberedBounds{}; GetClientRect(numbered, &numberedBounds);
    HDC numberedDc = GetDC(numbered); SIZE numberedSize{};
    const auto numberedFont = SelectObject(numberedDc, reinterpret_cast<HFONT>(SendMessageW(numbered, WM_GETFONT, 0, 0)));
    const auto numberedText = Title(numbered);
    GetTextExtentPoint32W(numberedDc, numberedText.c_str(), int(numberedText.size()), &numberedSize);
    SelectObject(numberedDc, numberedFont); ReleaseDC(numbered, numberedDc);
    Check(!numberedText.empty() && numberedSize.cx + 24 <= numberedBounds.right, "numbered-save caption fits in each real localized dialog");
    const auto keep = GetDlgItem(dialog, as::KeepPrevious);
    RECT bounds{}; GetClientRect(keep, &bounds);
    HDC labelDc = GetDC(keep); SIZE labelSize{};
    auto labelFont = SelectObject(labelDc, reinterpret_cast<HFONT>(SendMessageW(keep, WM_GETFONT, 0, 0)));
    const auto keepText = Title(keep);
    GetTextExtentPoint32W(labelDc, keepText.c_str(), static_cast<int>(keepText.size()), &labelSize);
    SelectObject(labelDc, labelFont); ReleaseDC(keep, labelDc);
    Check(labelSize.cx + 24 <= bounds.right, "PMM1 label fits in every language");
    Check(Title(GetDlgItem(dialog, as::Enabled)) == as::Text(c->app, L"启用定时自动备份", L"Enable automatic backups", L"定期バックアップを有効にする"),
        "checkbox controls periodic saving only");
    const HWND explanation = GetDlgItem(dialog, as::Explanation);
    const auto text = Title(explanation);
    if (effectProbe >= 0) {
        const bool enabled = effectProbe == 2;
        Check(text == as::Text(c->app, enabled ? L"当前 .emm 保存已开启。" : L"当前 .emm 保存未开启。",
            enabled ? L".emm saving is on." : L".emm saving is off.", enabled ? L".emm の同時保存：有効" : L".emm の同時保存：無効"),
            "real explanation distinguishes checked unchecked and missing MME menu state without loading MME");
    }
    RECT available{}; GetClientRect(explanation, &available);
    RECT measured = available; HDC dc = GetDC(explanation);
    const auto font = reinterpret_cast<HFONT>(SendMessageW(explanation, WM_GETFONT, 0, 0));
    const auto oldFont = SelectObject(dc, font);
    DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, oldFont); ReleaseDC(explanation, dc);
    Check(measured.bottom <= available.bottom, "concise backup explanation fits in all languages");
    if (dialogAction == 0) {
        SetDlgItemInt(dialog, as::Interval, 22, FALSE);
        CheckDlgButton(dialog, as::Enabled, BST_UNCHECKED);
        CheckDlgButton(dialog, as::KeepPrevious, c->value.keepPrevious ? BST_UNCHECKED : BST_CHECKED);
        CheckDlgButton(dialog, as::NumberedManual, c->value.numberedManualVersions ? BST_UNCHECKED : BST_CHECKED);
        as::DialogProc(dialog, WM_COMMAND, IDCANCEL, 0);
    } else {
        if (dialogAction == 1) {
            SetDlgItemInt(dialog, as::Interval, 0, FALSE);
            expectedWarning = true; as::DialogProc(dialog, WM_COMMAND, IDOK, 0); expectedWarning = false;
            Check(as::Current().intervalMinutes != 0, "invalid zero interval is not committed");
        }
        SetDlgItemInt(dialog, as::Interval, 2, FALSE);
        SetDlgItemInt(dialog, as::Limit, 3, FALSE);
        CheckDlgButton(dialog, as::Overwrite, BST_CHECKED);
        const int combination = dialogAction >= 3 ? dialogAction - 3 : -1;
        CheckDlgButton(dialog, as::Enabled, (combination >= 0 ? (combination & 1) != 0 : dialogAction == 1) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, as::KeepPrevious, (combination < 0 || (combination & 2)) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, as::NumberedManual, (combination < 0 || (combination & 4)) ? BST_CHECKED : BST_UNCHECKED);
        as::DialogProc(dialog, WM_COMMAND, IDOK, 0);
    }
    return TRUE;
}
void DialogTests(MMDApp* app) {
    for (int language = 0; language < 3; ++language) {
        app->EnglishUI() = static_cast<unsigned char>(language);
        RefreshMenuLanguage(app);
        const auto help = Help(app->MainWindow());
        Check(help != nullptr, "settings belongs to Help menu");
        wchar_t caption[80]{};
        GetMenuStringW(help, as::kSettingsCommand, caption, 80, MF_BYCOMMAND);
        Check(std::wstring(caption) == (language == 2 ? L"自动备份设置…" : language == 0 ? L"自動バックアップ設定…" : L"Automatic backup settings…"), "single settings item translated");
        Check(((GetMenuState(help, as::kSettingsCommand, MF_BYCOMMAND) & MF_CHECKED) != 0) == as::Current().enabled,
            "settings menu item itself reflects the automatic backup state");
        const auto count = GetMenuItemCount(help);
        for (int n = 0; n < 3; ++n) as::RefreshMenu(app);
        Check(count == GetMenuItemCount(help), "refresh never duplicates menu item");
        for (int action : {0, 3, 4, 5, 6, 7, 8, 9, 10, 1, 2}) {
            dialogAction = action;
            as::DialogContext c{app, as::Current()};
            const auto before = as::Current();
            const auto beforeFile = Bytes(root / L"autosave.ini");
            const auto result = UiDialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(as::kDialog),
                app->MainWindow(), Probe, reinterpret_cast<LPARAM>(&c));
            Check(result == (dialogAction ? IDOK : IDCANCEL), "settings dialog commits or cancels correctly");
            const int combination = dialogAction >= 3 ? dialogAction - 3 : -1;
            Check(dialogAction ? as::Current().enabled == (combination >= 0 ? (combination & 1) != 0 : dialogAction == 1) &&
                as::Current().intervalMinutes == 2 && as::Current().maxBackups == 3 && as::Current().overwriteOldest &&
                as::Current().keepPrevious == (combination < 0 || (combination & 2) != 0) &&
                as::Current().numberedManualVersions == (combination < 0 || (combination & 4) != 0) :
                as::Current().enabled == before.enabled && as::Current().intervalMinutes == before.intervalMinutes &&
                as::Current().keepPrevious == before.keepPrevious && as::Current().numberedManualVersions == before.numberedManualVersions &&
                beforeFile == Bytes(root / L"autosave.ini"),
                "localized dialog commits all independent flag combinations while cancel preserves cached and persisted preferences");
            const auto reloaded = as::LoadSettings(root / L"autosave.ini");
            Check(reloaded.enabled == as::Current().enabled && reloaded.keepPrevious == as::Current().keepPrevious &&
                reloaded.numberedManualVersions == as::Current().numberedManualVersions, "dialog options survive actual INI reload after commit or cancellation");
        }
        for (effectProbe = 0; effectProbe < 3; ++effectProbe) {
            struct MenuSwap {
                HWND window; HMENU old, temporary;
                explicit MenuSwap(HWND hwnd) : window(hwnd), old(GetMenu(hwnd)), temporary(CreateMenu()) {
                    Check(temporary && SetMenu(window, temporary), "install only an owned temporary menu for MME status fixture");
                }
                ~MenuSwap() { Check(SetMenu(window, old) != FALSE, "restore original complete menu after MME status fixture"); DestroyMenu(temporary); }
            } menu(app->MainWindow());
            if (effectProbe == 0) {
                const HMENU popup = CreatePopupMenu();
                Check(popup && AppendMenuW(popup, MF_STRING, 201, L"About") &&
                    AppendMenuW(menu.temporary, MF_POPUP, reinterpret_cast<UINT_PTR>(popup), L"Help"),
                    "create a Help menu without unrelated system commands");
                as::RefreshMenu(app);
                int commands = 0;
                for (int i = 0; i < GetMenuItemCount(popup); ++i)
                    if (!(GetMenuState(popup, i, MF_BYPOSITION) & MF_SEPARATOR)) ++commands;
                Check(commands == 2 && GetMenuState(popup, as::kSettingsCommand, MF_BYCOMMAND) != UINT(-1),
                    "automatic backup adds only settings and no separate toggle");
            }
            if (effectProbe) Check(AppendMenuW(menu.temporary, MF_STRING | (effectProbe == 2 ? MF_CHECKED : MF_UNCHECKED), 40022, L"owned effect-save state"),
                "create a checked or unchecked menu item without any MME DLL");
            Check((GetMenuState(menu.temporary,40022,MF_BYCOMMAND)==UINT(-1))==(effectProbe==0),"missing MME status case has no fake command");
            dialogAction = 0; as::DialogContext context{app,as::Current()}; const auto before = Bytes(root/L"autosave.ini");
            Check(UiDialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(as::kDialog),app->MainWindow(),Probe,
                reinterpret_cast<LPARAM>(&context))==IDCANCEL&&Bytes(root/L"autosave.ini")==before,
                "MME status inspection and cancellation do not change persistent settings");
        }
        effectProbe = -1;
    }
    app->EnglishUI() = 2;
    RefreshMenuLanguage(app);
}
unsigned RedMenuPixels(MMDApp* app) {
    RECT rect{}; GetWindowRect(app->MainWindow(), &rect);
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    HDC dc = GetWindowDC(app->MainWindow()), memory = CreateCompatibleDC(dc);
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w; info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
    void* pixels = nullptr;
    auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    auto old = SelectObject(memory, bitmap);
    PatBlt(memory, 0, 0, w, h, WHITENESS);
    as::PaintMenuWarning(app, memory);
    unsigned red = 0;
    auto* colors = static_cast<unsigned*>(pixels);
    for (int i = 0; i < w * h; ++i) {
        const unsigned c = colors[i];
        if (((c >> 16) & 255) > 120 && ((c >> 8) & 255) < 80 && (c & 255) < 80) ++red;
    }
    SelectObject(memory, old); DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(app->MainWindow(), dc);
    return red;
}
#include "installation_settings_checks.inc"
#include "autosave_warning_checks.hpp"
#include "autosave_empty_checks.hpp"
#include "autosave_permission_checks.hpp"

void CheckPendingSaveRotation(MMDApp* app) {
    const auto working = root / L"working.pmm";
    for (const bool queued : {false, true}) {
        const auto name = queued ? L"queued" : L"immediate";
        as::Settings value;
        value.enabled = true;
        value.maxBackups = 1;
        value.overwriteOldest = true;
        value.backupPattern = L"rotation_[/N]";
        value.directory = (root / name).wstring();
        Configure(app, value);
        CopyPathW(app->EnvFileName(), working.c_str());
        app->CurrentFrame() = 11;
        app->SceneModified() = 1;
        Check(as::BackupNow(app) == as::Result::Saved, "create an owned rotation candidate");
        const auto backups = as::Backups(value.directory);
        Check(backups.size() == 1, "one owned backup before recovery fixture");
        const auto& old = backups.front();
        const auto oldBytes = Bytes(old);
        const auto oldSidecar = plugins::PluginSidecar(old);
        const auto oldSidecarBytes = Bytes(oldSidecar);
        const auto oldHash = plugins::FileHash(old);
        const std::string saveId = plugins::StorageId();
        const auto stageBase = old.native() + L".mms-" + plugins::Wide(saveId);
        const fs::path oldStage(stageBase + L".old-pmm"), newStage(stageBase + L".new-pmm");
        const fs::path journal(old.native() + L".mms-save.json");
        fs::copy_file(old, oldStage);

        // Publish a real PMM fixture for the interrupted replacement's staged
        // generation. The schema-3 rollback record is accepted in both hosts.
        app->CurrentFrame() = 22;
        const auto proposed = root / (std::wstring(name) + L"-proposed.pmm");
        Check(SaveSceneCopy(app, proposed.c_str()), "write a distinct staged PMM fixture");
        fs::copy_file(proposed, newStage);
        const auto freshHash = plugins::FileHash(newStage);
        Check(freshHash != oldHash, "staged and public generations differ");
        const std::string record = "{\"schemaVersion\":3,\"members\":\"pmm-emm\",\"saveId\":\"" + saveId +
            "\",\"newMain\":\"" + freshHash + "\",\"oldMain\":\"" + oldHash +
            "\",\"versions\":[[\"" + oldHash + "\",\"\"],[\"\",\"\"]],\"effectStage\":1,\"decision\":\"rollback\"}";
        {
            std::ofstream output(journal, std::ios::binary);
            output << record;
            output.close();
            Check(static_cast<bool>(output), "write the interrupted manual save journal");
        }

        const auto expectDeferred = [&] {
            if (queued) {
                Check(as::QueueBackup(app), "queue a rotation against a reserved backup");
                background_save::Wait(app);
                Check(std::wstring_view(background_save::StatusText(app)) == L"备份数量已满，未覆盖旧备份。",
                    "report that no prior backup was replaced");
            } else {
                Check(as::BackupNow(app) == as::Result::Full, "defer synchronous rotation against a reserved backup");
            }
            Check(as::Backups(value.directory) == backups && Bytes(old) == oldBytes &&
                Bytes(oldSidecar) == oldSidecarBytes, "keep the old generation and withdraw the replacement");
        };
        expectDeferred();
        Check(Bytes(journal) == record && Bytes(oldStage) == oldBytes &&
            plugins::FileHash(newStage) == freshHash, "rotation leaves the waiting stages and journal untouched");

        plugins::RecoverProjectPair(old);
        Check(!fs::exists(journal) && !fs::exists(oldStage) && !fs::exists(newStage) &&
            Bytes(old) == oldBytes, "explicit recovery verifies and removes its own stages");

        const fs::path lockPath(old.native() + L".mms-save.lock");
        const HANDLE lock = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        Check(lock != INVALID_HANDLE_VALUE, "hold the project's actual save lock without a journal");
        expectDeferred();
        CloseHandle(lock);
        Check(as::BackupNow(app) == as::Result::Saved, "retry rotation after the reservation is cleared");
        const auto retained = as::Backups(value.directory);
        Check(retained.size() == 1 && retained.front() != old && !fs::exists(old) &&
            LoadSceneFile(retained.front().c_str()) && app->CurrentFrame() == 22,
            "normal rotation resumes and its new backup reopens");
    }
    std::printf("PASS pending save blocks backup rotation checks=%u\n", checks);
}

void CheckPartialBackupRotation(MMDApp* app) {
    const auto manual = root / L"working.pmm";
    for (bool queued : {false, true}) {
        as::Settings value;
        value.enabled = true;
        value.maxBackups = 3;
        value.overwriteOldest = true;
        value.backupPattern = L"rotation_[/N]";
        value.directory = (root / (queued ? L"queued" : L"immediate")).wstring();
        Configure(app, value);
        CopyPathW(app->EnvFileName(), manual.c_str());
        for (int frame : {11, 22, 33}) {
            app->CurrentFrame() = frame;
            app->SceneModified() = 1;
            Check(as::BackupNow(app) == as::Result::Saved, "create the existing backup generations");
        }
        auto old = as::Backups(value.directory);
        Check(old.size() == 3, "three generations before lowering the limit");
        std::sort(old.begin(), old.end());
        // File names order in the opposite direction for the oldest backup.
        // The remaining two share the same timestamp; the lexical first is held open.
        const auto& oldest = old[2];
        const auto& second = old[0];
        const auto& newest = old[1];
        const auto now = fs::file_time_type::clock::now();
        fs::last_write_time(oldest, now - std::chrono::seconds(30));
        fs::last_write_time(second, now - std::chrono::seconds(20));
        fs::last_write_time(newest, now - std::chrono::seconds(20));
        Check(as::Backups(value.directory) == std::vector<fs::path>{oldest, second, newest},
              "use mtime ahead of names and break equal mtimes lexically");
        const auto lockedBytes = Bytes(second), newestBytes = Bytes(newest);
        value.maxBackups = 1;
        Configure(app, value);
        HANDLE locked = CreateFileW(second.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(locked != INVALID_HANDLE_VALUE, "hold the second oldest generation open");
        app->CurrentFrame() = 44;
        app->CameraDistance() = -84;
        app->SceneModified() = 1;
        auto result = as::Result::Saved;
        if (queued) {
            Check(as::QueueBackup(app), "queue rotation with a later sharing conflict");
            background_save::Wait(app);
        } else {
            result = as::BackupNow(app);
        }
        CloseHandle(locked);
        const auto retained = as::Backups(value.directory);
        Check(!fs::exists(oldest) && retained.size() == 3 &&
              Bytes(second) == lockedBytes && Bytes(newest) == newestBytes,
              "partial rotation keeps both remaining generations and the new backup");
        Check(result == as::Result::Saved && (!queued ||
            std::wstring_view(background_save::StatusText(app)) == L"备份已保存，但未能清理全部旧备份。"),
            "report the saved backup and incomplete cleanup");
        const auto fresh = retained.back();
        Check(fresh != newest && app->SceneModified() && fs::path(app->EnvFileName()) == manual,
              "published backup keeps the working project and its unsaved edits");
        Check(LoadSceneFile(fresh.c_str()) && app->CurrentFrame() == 44 && app->CameraDistance() == -84,
              "open the backup kept after partial rotation");
        CopyPathW(app->EnvFileName(), manual.c_str());
        app->CurrentFrame() = 55;
        app->SceneModified() = 1;
        Check(as::QueueBackup(app), "queue another backup after closing the held file");
        background_save::Wait(app);
        const auto final = as::Backups(value.directory);
        Check(final.size() == 1 && LoadSceneFile(final[0].c_str()) && app->CurrentFrame() == 55,
              "retry reaches the new limit and its backup opens");
        CopyPathW(app->EnvFileName(), manual.c_str());
        const auto finalBytes = Bytes(final.front());
        locked = CreateFileW(final.front().c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(locked != INVALID_HANDLE_VALUE, "hold the only retained generation open");
        if (queued) {
            Check(as::QueueBackup(app), "queue a backup blocked before any old removal");
            background_save::Wait(app);
            Check(std::wstring_view(background_save::StatusText(app)) == L"备份数量已满，未覆盖旧备份。",
                  "a conflict before the first removal still reports no replacement");
        } else {
            Check(as::BackupNow(app) == as::Result::Full, "unchanged immediate full-folder result");
        }
        CloseHandle(locked);
        Check(as::Backups(value.directory) == final && Bytes(final.front()) == finalBytes,
              "a conflict before the first removal keeps the previous generation and withdraws the candidate");
    }
    std::puts("PASS partial backup rotation and reopen");
}

void ErrorLanguageChecks() {
    auto app = std::make_unique<MMDApp>();
    constexpr const wchar_t* intervals[] = {L"バックアップ間隔は 1～1440 分で指定してください。",
        L"Set the backup interval to 1–1440 minutes.", L"备份间隔须为 1 至 1440 分钟。"};
    constexpr const wchar_t* prefixes[] = {L"不明なプレースホルダー：", L"Unknown token: ", L"未知占位符："};
    constexpr const wchar_t* reserved[] = {L"このファイル名はシステムで予約されています。",
        L"This filename is reserved.", L"此文件名由系统保留。"};
    constexpr const wchar_t* createFailed[] = {L"バックアップフォルダーを作成できません。",
        L"Cannot create the backup folder.", L"无法创建备份文件夹"};
    // An existing file cannot contain a subfolder. Fail before any settings I/O.
    wchar_t executable[32768]{};
    const auto length = GetModuleFileNameW(nullptr, executable, _countof(executable));
    Check(length && length < _countof(executable), "locate test executable");
    const auto directory = (fs::path(executable) / L"备份😀").wstring();
    std::wstring error;
    for (unsigned char language : {2, 1, 0, 2}) {
        app->EnglishUI() = language;
        as::Settings settings;
        settings.directory = directory;
        settings.enabled = true;
        settings.intervalMinutes = 0;
        Check(!as::Configure(app.get(), settings, error) && error == intervals[language],
              "invalid interval follows the live UI language");
        settings.intervalMinutes = 1;
        settings.backupPattern = L"[/NAME]_[/未知😀]";
        Check(!as::Configure(app.get(), settings, error) && error == std::wstring(prefixes[language]) + L"[/未知😀]",
              "invalid backup pattern preserves the complete Unicode token");
        settings.backupPattern = save_naming::BackupDefault;
        settings.incrementPattern = L"CON";
        Check(!as::Configure(app.get(), settings, error) && error == reserved[language],
              "incremental save propagates the reserved-name error in the same language");
        settings.incrementPattern = save_naming::IncrementDefault;
        Check(as::Validate(settings, error, language) && error.empty(), "valid settings clear a previous diagnostic");
        Check(!as::Configure(app.get(), settings, error) && error.find(createFailed[language]) == 0 &&
              error.find(settings.directory) != std::wstring::npos, "folder error retains the full Unicode path");
    }
    std::printf("PASS autosave error languages checks=%u\n", checks);
}
}
int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // This branch must precede every production initializer, window and hook.
    if (argc >= 3 && std::wstring(argv[2]) == L"--dialog-layout-only") {
        try { return backup_layout::Run(argc, argv); }
        catch (const std::exception& error) {
            std::fprintf(stderr, "FAIL dialog-layout: %s\n", error.what()); return 1;
        }
    }
    if (argc == 2 && std::wstring(argv[1]) == L"--error-language") { ErrorLanguageChecks(); return 0; }
    Check(argc >= 2, "disposable artifact folder required"); root = fs::absolute(argv[1]);
    wchar_t executable[32768]{};
    Check(GetModuleFileNameW(nullptr, executable, 32768) != 0, "find actual test EXE");
    crashDirectory = fs::path(executable).parent_path() / L"data" / L"backups";
    const std::wstring mode = argc == 3 ? argv[2] : L"";
    if(mode.find(L"--settings-")==0){SettingsLocationChecks(executable,mode);return 0;}
    const bool fullWarningMode = mode.find(L"--full-") == 0;
    Check(fullWarningMode || !fs::exists(crashDirectory), "test requires a fresh isolated EXE directory");
    fs::create_directories(root);
    const auto config = root / L"autosave.ini";
    SetEnvironmentVariableW(L"MIKUMIKUSTUDIO_AUTOSAVE_CONFIG", config.c_str());
    SetEnvironmentVariableW(L"LOCALAPPDATA", (root / L"profile").c_str());
    if (mode == L"--backup-directory-retry") {
        const auto recent = root / L"recent.txt";
        Check(!fs::exists(recent) && SetEnvironmentVariableW(L"MMS_RECENT_PROJECTS_FILE", recent.c_str()),
              "use only fresh isolated recent projects");
    }
    as::Result allocationResult = as::Result::Busy;
    FailNextAllocation([&] { allocationResult = as::BackupNow(nullptr, true); },
        "crash backup catches allocation failure during first settings load");
    Check(allocationResult == as::Result::Failed, "failed initial settings load reports failed backup");
    FailNextAllocation([&] { as::Tick(nullptr, GetTickCount64()); },
        "idle processing catches allocation failure during first settings load");
    const bool defaultCrash = mode == L"--crash-default";
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    Check(MH_Initialize() == MH_OK, "install background test guards");
    MH_CreateHook(reinterpret_cast<void*>(&MessageBoxW), reinterpret_cast<void*>(&MessageW), nullptr);
    MH_CreateHook(reinterpret_cast<void*>(&MessageBoxA), reinterpret_cast<void*>(&MessageA), nullptr);
    MH_CreateHook(reinterpret_cast<void*>(&MessageBeep), reinterpret_cast<void*>(&NoBeep), nullptr);
    Check(MH_CreateHook(reinterpret_cast<void*>(&ShowWindow), reinterpret_cast<void*>(&Hide), reinterpret_cast<void**>(&originalShow)) == MH_OK, "hide all test windows");
    Check(MH_CreateHook(reinterpret_cast<void*>(&IsWindowVisible), reinterpret_cast<void*>(&VisibleForWarning),
        reinterpret_cast<void**>(&originalVisible)) == MH_OK, "control the capacity warning owner's visibility check");
    Check(MH_EnableHook(MH_ALL_HOOKS) == MH_OK, "enable background guards");
    auto hook = SetWindowsHookExW(WH_CBT, HideCreated, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "prevent activation");
    auto* app = new MMDApp; g_Block = app; app->state = MMDAppState{}; app->InitDefaults();
    Check(InitMainWindowAndD3D(app, GetModuleHandleW(nullptr), SW_HIDE), "initialize hidden production app");
    app->EnglishUI() = 2; RefreshMenuLanguage(app);
    SetWindowPos(app->MainWindow(), nullptr, 0, 0, 1600, 800, SWP_NOACTIVATE | SWP_NOZORDER);
    as::Initialize(app);
    if (mode == L"--partial-rotation" || mode == L"--pending-save-rotation") {
        if (mode == L"--pending-save-rotation") CheckPendingSaveRotation(app);
        else CheckPartialBackupRotation(app);
        as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
        return 0;
    }
    if (mode == L"--directory-permissions") {
        visibleWarningOwner = app->MainWindow();
        CheckDirectoryPermissions(app);
        visibleWarningOwner = nullptr;
        as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
        return 0;
    }
    if (mode == L"--backup-directory-retry") {
        CheckBackupDirectoryRetry(app);
        as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
        return 0;
    }
    if (mode == L"--empty-project") {
        CheckEmptyProjectBackup(app);
        as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
        std::printf("PASS empty-project autosave checks=%u\n", checks);
        return 0;
    }
    if (fullWarningMode) {
        visibleWarningOwner = app->MainWindow();
        CheckFullWarnings(app, config, mode);
        visibleWarningOwner = nullptr;
        Check(!IsWindowVisible(app->MainWindow()), "warning test stays hidden");
        as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
        std::printf("PASS backup full warning checks=%u\n", checks);
        return 0;
    }
    Check(!as::Current().enabled && !as::Current().keepPrevious && !as::Current().numberedManualVersions && as::Current().intervalMinutes == 1,
        "periodic and previous-version saving both default off with one minute interval");
    SettingsCodecChecks();
    // Restoring defaults in the directory checks still writes autosave.ini.
    if (!defaultCrash) BackupDirectoryChecks(app, config);
#if !MMD_ORIGINAL_PROFILE
    // The original-compatibility profile keeps the original antialias surface;
    // central settings are a full-build behavior.
    std::wstring aaError;
    SetEnvironmentVariableW(L"MMS_ANTIALIAS_CONFIG", nullptr);
    Check(antialias::Select(app, antialias::Algorithm::MmdOriginal, aaError),
        "select actual antialias preference through production settings path");
    std::string aaBody;
    Check(system_settings::ReadSection("antialias", aaBody) == system_settings::Result::Ok &&
        fs::is_regular_file(fs::path(executable).parent_path()/L"data"/L"settings.json") &&
        !fs::exists(fs::path(executable).parent_path()/L"data"/L"antialias.ini") &&
        settings_json::UInt(settings_json::Object(aaBody), "algorithm", unsigned(antialias::Algorithm::Count)) ==
            unsigned(antialias::Algorithm::MmdOriginal),
        "actual antialias selection persists in central settings without recreating separate INI");
#endif
    as::Settings value; value.enabled = true; value.directory = (root / L"自动备份").wstring(); value.maxBackups = 2;
    if (!defaultCrash) Configure(app, value);
    else Check(!fs::exists(config) && as::Current().directory == (fs::path(app->ExeDir()) / L"data" / L"backups").wstring(),
        "first-run crash recovery uses backups beside the executable with no saved configuration");
    const auto manual = root / L"工程原稿.pmm";
    LoadModelFile(app, (root / L"fixture" / L"fixture.pmd").c_str(), false);
    Check(app->ModelSlot(0) && mdl::Mdl(app->ModelSlot(0))->boneCount == 1, "load real model fixture");
    wcscpy_s(app->EnvFileName(), 256, manual.c_str());
    app->CurrentFrame() = 11; app->SceneModified() = 1;
    SaveSceneFile(app);
    Check(app->SceneModified() == 0 && fs::exists(manual), "manual save remains user-triggered");
    SeedPluginData(app, manual);
    const auto original = Bytes(manual);
    app->CurrentFrame() = 222; app->CameraDistance() = -77; app->SceneModified() = 1;
    mdl::Mdl(app->ModelSlot(0))->boneTable[0].trans[0] = 3.5f;
    mdl::Mdl(app->ModelSlot(0))->boneKeys[0].position[0] = 2.25f;
    app->PmmProjectSettings().sortingPrecisionEdited = true;
    const auto title = Title(app->MainWindow());
    const auto layout = app->WindowLayoutReady();
    const bool callbackCrash = mode == L"--crash-callback" || mode == L"--crash-window";
    const bool workerCrash = mode == L"--crash-worker" || mode == L"--crash-stale";
    crashChild = mode == L"--crash" || mode == L"--crash-disabled" || defaultCrash || callbackCrash;
    if (crashChild || workerCrash) {
        if (mode == L"--crash-disabled" || callbackCrash || workerCrash) {
            value.enabled = false; Configure(app, value);
            Check(!as::LoadSettings(config).enabled, "periodic saving is explicitly disabled in persisted settings");
        }
        std::ofstream(root / L"original-before-crash.bin", std::ios::binary) << original;
        runtime_log::Initialize();
        runtime_log::SetUiLanguage(1); // Match the title intercepted by MessageW on all Windows locales.
        as::Initialize(app);
        if (callbackCrash || workerCrash) {
            const auto workerFault = [] {
                std::thread worker([] { as::TryCrashBackup(EXCEPTION_ACCESS_VIOLATION); });
                worker.join();
            };
            workerFault();
            Check(NoCrashBackup(), "unarmed worker cannot serialize a live project");
            app->CurrentFrame() = 111;
            Check(as::RefreshCrashBackup(app, GetTickCount64()), "arm recovery on a safe UI tick");
            Check(!as::RefreshCrashBackup(app, GetTickCount64() + 6000),
                  "do not freeze an unchanged scene every five seconds");
            app->CurrentFrame() = 222;
            Check(as::RefreshCrashBackup(app, GetTickCount64() + 6000),
                  "edits refresh without rendering when no participant defers capture");
            Check(as::RefreshCrashBackup(app, GetTickCount64() + 61000),
                  "refresh provider state even without further edits");
            Check(NoCrashBackup() && as::Backups(value.directory).empty() &&
                  app->SceneModified() && fs::path(app->EnvFileName()) == manual && Bytes(manual) == original,
                  "arming recovery preserves the dirty scene and creates no periodic or crash file");
            as::TryCrashBackup(EXCEPTION_STACK_OVERFLOW);
            as::TryCrashBackup(0xC0000374);
            Check(NoCrashBackup(), "stack and heap corruption skip disk publication");

            // A fault after the snapshot must never serialize transient plugin state.
            app->CurrentFrame() = 333;
            app->CameraDistance() = -12;
            mdl::Mdl(app->ModelSlot(0))->boneTable[0].trans[0] = 6.0f;
            app->SceneModified() = 1;
            Check(!as::RefreshCrashBackup(app, GetTickCount64()), "coalesce rapid edits");
            if (workerCrash) {
                if (mode == L"--crash-stale") {
                    const auto generation = app->SceneGeneration();
                    Check(LoadSceneFile(manual.c_str()) && app->SceneGeneration() != generation &&
                          app->CurrentFrame() == 11, "reopen the manual original in a new scene generation");
                    workerFault();
                    Check(NoCrashBackup() && Bytes(manual) == original,
                          "a worker cannot publish a previous scene's snapshot");
                    CheckManualPluginData();
                } else {
                    workerFault();
                    Check(app->CurrentFrame() == 333 && app->CameraDistance() == -12 && app->SceneModified(),
                          "worker publication leaves current UI state untouched");
                    CheckCrashRecovery();
                }
                as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
                std::printf("PASS worker recovery checks=%u\n", checks);
                return 0;
            }
            if (mode == L"--crash-window") {
                Check(!plugins::InCallback(), "a foreign window procedure bypasses callback accounting");
                RaiseException(0xE1234567, EXCEPTION_NONCONTINUABLE, 0, nullptr);
                return 3;
            }
            auto* target = reinterpret_cast<void*>(&plugins::InCallback);
            Check(MH_CreateHook(target, reinterpret_cast<void*>(&CallbackProbe),
                                reinterpret_cast<void**>(&originalInCallback)) == MH_OK &&
                  MH_EnableHook(target) == MH_OK, "simulate the plugin reentrancy guard");
            inSimulatedCallback = true;
            Check(plugins::InCallback() && !SaveSceneCopy(app, (root / L"blocked.pmm").c_str()),
                  "normal capture is blocked inside the plugin callback");
        }
        RaiseException(0xE1234567, EXCEPTION_NONCONTINUABLE, 0, nullptr);
        return 3;
    }
    value.keepPrevious = true; value.numberedManualVersions = true; Configure(app, value);
    Check(as::BackupNow(app) == as::Result::Saved, "first real PMM backup");
    auto backups = as::Backups(value.directory);
    Check(backups.size() == 1 && backups[0].filename().wstring().find(L"工程原稿_autosave_") == 0, "original name and timestamp in backup filename");
    Check(Bytes(manual) == original && std::wstring(app->EnvFileName()) == manual.wstring(), "backup never overwrites or retargets manual project");
    Check(app->SceneModified() == 1 && app->PmmProjectSettings().sortingPrecisionEdited &&
        app->WindowLayoutReady() == layout && Title(app->MainWindow()) == title, "backup preserves dirty flags, layout and title");
    Check(!pmm_extension::Find(app->PmmProjectSettings().document, as::kOwnershipKey), "backup marker does not pollute live project");
    Check(pmm_extension::Find(Extension(backups[0]), as::kOwnershipKey) != nullptr, "backup is verifiably owned by MMS");
    CheckPluginData(backups[0]);
    CheckManualPluginData();
    const auto first = backups[0];
    Check(!SaveSceneCopy(app, first.c_str()), "copy writer refuses existing destination");
    Check(as::BackupNow(app) == as::Result::Saved && as::FolderFull(), "reaching capacity sets full warning immediately");
    Check(RedMenuPixels(app) > 0, "warning paints red pixels in menu bar without showing a window");
    Check(as::BackupNow(app) == as::Result::Full && as::Backups(value.directory).size() == 2, "default capacity policy stops saving");
    const auto sentinel = fs::path(value.directory) / L"manual_autosave_20261012_000000_000.pmm";
    std::ofstream(sentinel) << "ordinary user file";
    const fs::path sentinelSide(sentinel.native() + L".mms-plugins.json");
    std::ofstream(sentinelSide) << "ordinary user sidecar";
    Check(as::Backups(value.directory).size() == 2, "filename imitation is not an owned backup");
    value.overwriteOldest = true; Configure(app, value);
    Check(as::BackupNow(app) == as::Result::Saved && as::Backups(value.directory).size() == 2, "opt-in rotation maintains capacity");
    Check(!fs::exists(first) && Bytes(sentinel) == "ordinary user file", "rotation deletes oldest backup and protects unrelated files");
    Check(!fs::exists(first.native()+L".mms-plugins.json"),"rotation removes only the matching plugin sidecar");
    Check(Bytes(sentinelSide) == "ordinary user sidecar", "rotation preserves unrelated manual sidecars");
    for (const auto& retained : as::Backups(value.directory)) CheckPluginData(retained);
    CheckNoManualBackupVersions(value.directory);
    CheckManualPluginData();
    const auto beforeFailure = as::Backups(value.directory);
    const auto sidecarCount = [&]() {
        unsigned count = 0;
        for (const auto& entry : fs::directory_iterator(value.directory))
            if (entry.path().filename().wstring().find(L".mms-plugins.json") != std::wstring::npos) ++count;
        return count;
    };
    const auto sidecarsBeforeFailure = sidecarCount();
    const auto protectedBytes = Bytes(beforeFailure.front());
    HANDLE protectedBackup = CreateFileW(beforeFailure.front().c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(protectedBackup != INVALID_HANDLE_VALUE, "prevent deletion of the oldest backup during rotation");
    const auto failedRotation = as::BackupNow(app);
    CloseHandle(protectedBackup);
    Check(failedRotation == as::Result::Full && as::Backups(value.directory) == beforeFailure &&
        Bytes(beforeFailure.front()) == protectedBytes && sidecarCount() == sidecarsBeforeFailure,
        "failed rotation preserves old backups and removes both files of the new pair");
    for (const auto& retained : beforeFailure) CheckPluginData(retained);
    std::wstring longName(220, L'a'); longName += L".pmm";
    wcscpy_s(app->EnvFileName(), 256, longName.c_str());
    Check(as::BackupNow(app) == as::Result::Failed && as::Backups(value.directory) == beforeFailure, "failed new save never removes previous backups");
    wcscpy_s(app->EnvFileName(), 256, manual.c_str());
    const auto lockPath = fs::path(value.directory) / L".mms-autosave.lock";
    HANDLE lock = CreateFileW(lockPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    Check(lock != INVALID_HANDLE_VALUE && as::BackupNow(app) == as::Result::Busy, "another instance's folder lock prevents concurrent rotation");
    CloseHandle(lock);
    { ScopedSceneMutation mutation(*app); Check(as::BackupNow(app) == as::Result::Busy, "partial project mutations defer backup"); }
    app->PlaybackActive() = 1; Check(as::BackupNow(app) == as::Result::Busy, "playback defers periodic backup"); app->PlaybackActive() = 0;
    value.directory = (root / L"timer").wstring(); value.maxBackups = 1; value.overwriteOldest = false; Configure(app, value);
    const auto now = GetTickCount64();
    as::Tick(app, now + 59900); Check(as::Backups(value.directory).empty(), "one-minute timer does not save early");
    expectedFullWarning = true;
    as::Tick(app, now + 60001);
    Check(SceneSaveInProgress(), "timer schedules a background snapshot");
    background_save::Wait(app);
    as::Tick(app, now + 60002);
    Check(as::FolderFull() && fullWarnings == 0 && !IsWindowVisible(app->MainWindow()),
        "a hidden editor defers the capacity warning");
    visibleWarningOwner = app->MainWindow();
    as::Tick(app, now + 60003);
    visibleWarningOwner = nullptr;
    expectedFullWarning = false;
    Check(as::Backups(value.directory).size() == 1, "one-minute timer writes a backup when due");
    CheckNoManualBackupVersions(value.directory);
    Check(!fs::exists(manual.wstring()+L"1")&&!fs::exists(manual.wstring()+L"2"),
        "periodic backups never rotate the manual project even when both manual-version switches are enabled");
    Check(fullWarnings == 1 && as::FolderFull(), "timer warns immediately when its new backup fills the folder");
    as::TryCrashBackup(EXCEPTION_STACK_OVERFLOW); as::TryCrashBackup(0xC0000374);
    std::thread worker([] { as::TryCrashBackup(EXCEPTION_ACCESS_VIOLATION); }); worker.join();
    Check(as::Backups(value.directory).size() == 1 && NoCrashBackup(), "unsafe heap/stack and foreign-thread faults skip crash serialization");
    as::TryCrashBackup(EXCEPTION_ACCESS_VIOLATION);
    backups = as::Backups(crashDirectory);
    Check(backups.size() == 1 && backups.back().filename().wstring().find(L"_crash") != std::wstring::npos &&
        as::Backups(value.directory).size() == 1, "safe crash path uses EXE backups instead of the periodic folder");
    CheckPluginData(backups.back());
    CheckNoManualBackupVersions(crashDirectory);
    value.keepPrevious = false; value.numberedManualVersions = false; Configure(app, value);
    wcscpy_s(app->EnvFileName(), 256, backups.back().c_str());
    LoadSceneFile();
    Check(app->CurrentFrame() == 222 && app->CameraDistance() == -77, "production loader restores current frame and camera from crash backup");
    Check(app->ModelSlot(0) && mdl::Mdl(app->ModelSlot(0))->boneKeys[0].position[0] == 2.25f &&
        mdl::Mdl(app->ModelSlot(0))->boneTable[0].trans[0] == 3.5f, "production loader restores keyframes and unregistered model pose");
    Check(Bytes(manual) == original, "roundtrip never touches the manual original");
    CheckRestoredPluginData(app);
    // An explicit Save of a recovered copy makes it a user-controlled file.
    app->SceneModified() = 1; SaveSceneFile(app);
    Check(!pmm_extension::Find(Extension(backups.back(), true), as::kOwnershipKey), "manual save removes rotation ownership");
    Check(as::Backups(crashDirectory).empty(), "manually saved recovered file is excluded from automatic rotation");
    const auto recoveredManual = backups.back();
    const auto recoveredManualBytes = Bytes(recoveredManual);
    const fs::path recoveredSide(recoveredManual.native() + L".mms-plugins.json");
    const auto recoveredSideBytes = Bytes(recoveredSide);
    CheckPluginData(recoveredManual);
    NamingTests(app);
    DialogTests(app);
    Check(warnings == 3, "invalid settings rejected in each language");
    value = as::Current(); value.enabled = false; Configure(app, value);
    Check(!(GetMenuState(Help(app->MainWindow()), as::kSettingsCommand, MF_BYCOMMAND) & MF_CHECKED), "unchecked settings item when disabled");
    Check(!as::FolderFull() && !RedMenuPixels(app), "folder below limit shows no warning");
    Check(as::BackupNow(app) == as::Result::Disabled, "disabled setting prevents periodic backups only");
    const auto beforeDisabled = as::Backups(value.directory).size();
    as::Tick(app, GetTickCount64() + 180000);
    Check(as::Backups(value.directory).size() == beforeDisabled, "timer never saves when periodic checkbox is off");
    as::TryCrashBackup(EXCEPTION_ACCESS_VIOLATION);
    Check(as::Backups(crashDirectory).size() == 1 && as::Backups(value.directory).size() == beforeDisabled,
        "crash recovery stays armed in EXE backups after disabling periodic saving");
    const auto disabledCrash = as::Backups(crashDirectory).front();
    CheckPluginData(disabledCrash);
    Check(Bytes(manual) == original, "always-on crash copy preserves manual original");
    value.maxBackups = static_cast<unsigned>(beforeDisabled); value.overwriteOldest = false; Configure(app, value);
    Check(as::FolderFull() && RedMenuPixels(app), "full-folder warning remains visible with periodic saving off");
    value.maxBackups = 1; Configure(app, value);
    Check(as::BackupNow(app, true) == as::Result::Full, "crash recovery respects its own folder's no-overwrite capacity policy");
    value.overwriteOldest = true; Configure(app, value);
    Check(as::BackupNow(app, true) == as::Result::Saved && as::Backups(crashDirectory).size() == value.maxBackups,
        "crash recovery rotates old backups only when authorized");
    Check(!fs::exists(disabledCrash) && !fs::exists(disabledCrash.native() + L".mms-plugins.json"),
        "crash rotation removes the old PMM and its plugin sidecar together");
    CheckPluginData(as::Backups(crashDirectory).front());
    Check(Bytes(recoveredManual) == recoveredManualBytes && Bytes(recoveredSide) == recoveredSideBytes,
        "crash rotation preserves the manually saved recovery pair");
    CheckManualPluginData();
    value.maxBackups = 3; Configure(app, value);
    const auto persisted = as::LoadSettings(config);
    Check(!persisted.enabled && persisted.keepPrevious && persisted.numberedManualVersions && persisted.intervalMinutes == 2 && persisted.maxBackups == 3 && persisted.overwriteOldest,
        "all settings survive profile reload");
    auto invalid = value; invalid.intervalMinutes = 0; std::wstring error;
    Check(!as::Configure(app, invalid, error), "zero minutes cannot be saved");
    invalid = value; invalid.maxBackups = 0; Check(!as::Configure(app, invalid, error), "zero capacity cannot be saved");
    wcscpy_s(app->EnvFileName(),256,manual.c_str());LoadSceneFile();
    value.directory=(root/L"custom-names").wstring();value.backupPattern=L"自定义_[/NAME]_[/YYYY]_[/N]";
    value.maxBackups=1;value.overwriteOldest=true;value.enabled=true;Configure(app,value);
    Check(as::BackupNow(app)==as::Result::Saved,"custom naming writes a real backup");
    auto custom=as::Backups(value.directory);
    Check(custom.size()==1 && custom[0].filename().wstring().find(L"自定义_")==0 &&
        custom[0].filename().wstring().find(L"_autosave_")==std::wstring::npos,"ownership recognizes custom names without the old autosave substring");
    const auto foreign=fs::path(value.directory)/L"自定义_user_001.pmm";
    std::ofstream(foreign)<<"user file";
    Check(as::QueueBackup(app),"custom named periodic save queues successfully");background_save::Wait(app);
    Check(as::Backups(value.directory).size()==1 && !fs::exists(custom[0]) && Bytes(foreign)=="user file",
        "custom named rotation only removes owned backups");
    const auto recovered=as::Backups(value.directory).front();
    wcscpy_s(app->EnvFileName(),256,recovered.c_str());LoadSceneFile();
    Check(as::BackupNow(app)==as::Result::Full,"active recovery file stays protected when it is the only backup");
    value.maxBackups=2;Configure(app,value);
    Check(as::BackupNow(app)==as::Result::Saved,"recovered custom backup can be backed up again");
    Check(as::Backups(value.directory).front().filename().wstring().find(L"自定义_自定义_")==std::wstring::npos,
        "recovery retains original stem without nesting the custom pattern");
    Check(!IsWindowVisible(app->MainWindow()), "production test stayed hidden throughout");
    as::Shutdown(); ShutdownCleanup(app); g_Block = nullptr; delete app; UnhookWindowsHookEx(hook);
    std::printf("PASS autosave checks=%u\n", checks);
}
