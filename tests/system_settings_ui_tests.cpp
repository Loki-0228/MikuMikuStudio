// Real modal settings UI, isolated files and hidden windows; no renderer or history runtime.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/system_settings_ui.hpp"
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/background_picture_source.hpp"
#include "../src/app/settings_json.hpp"
#include "../src/plugins/history_runtime.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

using namespace mikumikustudio;
namespace fs = std::filesystem;
namespace {
constexpr std::uint64_t MiB = 1024ull * 1024;
unsigned checks = 0;
fs::path settingsPath;
HWND owner = nullptr;
void Check(bool value, const char* text) {
    ++checks;
    if (!value) { std::fprintf(stderr, "FAIL %s\n", text); std::exit(1); }
}
std::string Bytes() {
    std::ifstream input(settingsPath, std::ios::binary);
    Check(input.good(), "read isolated settings bytes");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
plugins::Json Section(const char* name) {
    std::string value;
    Check(system_settings::ReadSection(name, value) == system_settings::Result::Ok, "read persisted settings section");
    return settings_json::Object(value);
}
void Unknowns() {
    Check(Section("history").At("futureHistory").At("keep").UInt() == 17 &&
          Section("resources").At("futureResource").At("keep").UInt() == 23 &&
          Section("settingsUiSentinel").At("keep").UInt() == 31,
          "settings save preserves unknown members and unrelated sections");
}
void Preferences(bool record, unsigned steps, unsigned historyMiB, unsigned sourceMiB) {
    const auto history = Section("history");
    Check(settings_json::Bool(history, "recordAdjustments", !record) == record &&
          history.At("steps").UInt() == steps && history.At("memoryMiB").UInt() == historyMiB &&
          Section("resources").At("backgroundPictureSourcesMiB").UInt() == sourceMiB,
          "real Save persists history and picture-source preferences together");
    Unknowns();
}
LRESULT CALLBACK Hidden(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (message == WM_WINDOWPOSCHANGING) {
        auto* position = reinterpret_cast<WINDOWPOS*>(lp);
        position->flags &= ~SWP_SHOWWINDOW;
        position->flags |= SWP_NOACTIVATE;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, Hidden, id);
    return DefSubclassProc(window, message, wp, lp);
}
LRESULT CALLBACK Guard(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND) {
        auto* create = reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;
        if (!(create->style & WS_CHILD)) {
            create->style &= ~WS_VISIBLE;
            create->dwExStyle |= WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW;
            create->x = create->y = -32000;
            Check(SetWindowSubclass(reinterpret_cast<HWND>(wp), Hidden, 1, 0) != FALSE,
                  "guard only this thread's modal windows against visibility");
        }
    }
    if (code == HCBT_ACTIVATE || code == HCBT_SETFOCUS) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}
struct Scenario {
    bool record, save;
    unsigned steps, historyMiB, sourceMiB;
    const wchar_t* invalid = nullptr;
    bool blockedWrite = false;
};
struct Driver {
    Scenario next;
    HWND dialog = nullptr, error = nullptr;
    unsigned ticks = 0, found = 0, errors = 0;
    unsigned ordinal = 0;
    const char* stage = "waiting-dialog";
    bool diagnosedMissing = false;
    bool busy = false, acted = false, expectError = false;
    bool initialRecord;
    unsigned initialSteps, initialHistory, initialSource;
    std::string before;
    media::PictureSourceBudgetUsage usage;
    static Driver* active;
    explicit Driver(Scenario scenario) : next(scenario), before(Bytes()), usage(media::GlobalPictureSourceBudget().Usage()) {
        const auto current = system_settings_ui::HistoryPreference();
        initialRecord = current.recordAdjustments;
        initialSteps = current.steps; initialHistory = current.memoryMiB;
        initialSource = Section("resources").At("backgroundPictureSourcesMiB").UInt();
    }
    static BOOL CALLBACK Describe(HWND window, LPARAM value) {
        const auto& self = *reinterpret_cast<Driver*>(value);
        wchar_t cls[80]{}; GetClassNameW(window, cls, 80);
        std::printf("UI case=%u enumerate hwnd=%p owner=%p expectedOwner=%p class=%ls enabled=%d visible=%d id101=%p id106=%p idOK=%p\n",
            self.ordinal, window, GetWindow(window, GW_OWNER), owner, cls, IsWindowEnabled(window), IsWindowVisible(window),
            GetDlgItem(window, 101), GetDlgItem(window, 106), GetDlgItem(window, IDOK));
        return TRUE;
    }
    static BOOL CALLBACK Find(HWND window, LPARAM value) {
        auto& self = *reinterpret_cast<Driver*>(value);
        wchar_t cls[80]{}; GetClassNameW(window, cls, 80);
        if (GetWindow(window, GW_OWNER) == owner && GetDlgItem(window, 101) && GetDlgItem(window, 106)) {
            if (!self.dialog) {
                self.dialog = window; ++self.found;
                std::printf("UI case=%u found dialog tick=%u hwnd=%p owner=%p enabled=%d visible=%d id101=%p id106=%p\n",
                    self.ordinal, self.ticks, window, GetWindow(window, GW_OWNER), IsWindowEnabled(window), IsWindowVisible(window),
                    GetDlgItem(window, 101), GetDlgItem(window, 106));
            }
        } else if (self.dialog && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId() &&
                   GetWindow(window, GW_OWNER) == self.dialog && !std::wcscmp(cls, L"#32770")) {
            Check(self.expectError, "only an expected invalid-input message box may open");
            Check(!IsWindowVisible(window), "validation message stays hidden");
            if (self.error != window) {
                self.error = window; ++self.errors;
                std::printf("UI case=%u found error tick=%u hwnd=%p owner=%p busy=%d stage=%s posting WM_CLOSE\n",
                    self.ordinal, self.ticks, window, GetWindow(window, GW_OWNER), int(self.busy), self.stage);
                Check(PostMessageW(window, WM_CLOSE, 0, 0) != FALSE,
                      "close only the expected owned MB_OK dialog without relying on its hidden button creation");
            }
        }
        return TRUE;
    }
    static void CALLBACK Poll(HWND, UINT, UINT_PTR, DWORD) {
        auto& self = *active;
        ++self.ticks;
        if (self.ticks == 500) {
            std::printf("UI case=%u TIMEOUT stage=%s busy=%d acted=%d expectedError=%d found=%u errors=%u dialog=%p valid=%d enabled=%d visible=%d\n",
                self.ordinal, self.stage, int(self.busy), int(self.acted), int(self.expectError), self.found, self.errors,
                self.dialog, IsWindow(self.dialog), IsWindowEnabled(self.dialog), IsWindowVisible(self.dialog));
            EnumThreadWindows(GetCurrentThreadId(), Describe, reinterpret_cast<LPARAM>(&self));
        }
        Check(self.ticks < 500, "real settings dialog completes within the local ten-second guard");
        EnumThreadWindows(GetCurrentThreadId(), Find, reinterpret_cast<LPARAM>(&self));
        if (!self.dialog && !self.diagnosedMissing) {
            self.diagnosedMissing = true;
            std::printf("UI case=%u first tick without ready dialog, stage=%s\n", self.ordinal, self.stage);
            EnumThreadWindows(GetCurrentThreadId(), Describe, reinterpret_cast<LPARAM>(&self));
        }
        if (self.busy || self.acted || !self.dialog || !IsWindowEnabled(self.dialog)) return;
        self.busy = self.acted = true;
        self.stage = "editing-controls";
        Check(!IsWindowVisible(self.dialog) && !IsWindowVisible(owner), "settings and its owner remain hidden");
        Check(GetDlgItem(self.dialog, 102) && GetDlgItem(self.dialog, 103) && GetDlgItem(self.dialog, 104),
              "existing history controls retain their public dialog identities");
        Check(IsDlgButtonChecked(self.dialog, self.initialRecord ? 101 : 102) == BST_CHECKED &&
              GetDlgItemInt(self.dialog, 103, nullptr, FALSE) == self.initialSteps &&
              GetDlgItemInt(self.dialog, 104, nullptr, FALSE) == self.initialHistory &&
              GetDlgItemInt(self.dialog, 106, nullptr, FALSE) == self.initialSource,
              "dialog initializes both preference groups from actual unified settings");
        CheckRadioButton(self.dialog, 101, 102, self.next.record ? 101 : 102);
        SetDlgItemInt(self.dialog, 103, self.next.steps, FALSE);
        SetDlgItemInt(self.dialog, 104, self.next.historyMiB, FALSE);
        SetDlgItemInt(self.dialog, 106, self.next.sourceMiB, FALSE);
        if (self.next.invalid || self.next.blockedWrite) {
            HANDLE locked = INVALID_HANDLE_VALUE;
            if (self.next.invalid) SetDlgItemTextW(self.dialog, 106, self.next.invalid);
            if (self.next.blockedWrite) {
                locked = CreateFileW(settingsPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                Check(locked != INVALID_HANDLE_VALUE, "exclusively hold only isolated settings during actual Save");
            }
            self.expectError = true;
            self.stage = self.next.blockedWrite ? "save-with-locked-file" : "save-invalid-value";
            std::printf("UI case=%u enter %s\n", self.ordinal, self.stage);
            SendMessageW(self.dialog, WM_COMMAND, IDOK, 0);
            std::printf("UI case=%u returned from rejected Save errors=%u dialogValid=%d enabled=%d\n",
                self.ordinal, self.errors, IsWindow(self.dialog), IsWindowEnabled(self.dialog));
            self.stage = "checking-rejected-save";
            self.expectError = false;
            Check(self.errors == 1 && IsWindow(self.dialog) && IsWindowEnabled(self.dialog),
                  "rejected Save closes its warning but keeps the editable settings dialog open");
            const auto current = media::GlobalPictureSourceBudget().Usage();
            if (self.next.blockedWrite) {
                LARGE_INTEGER size{};
                Check(GetFileSizeEx(locked, &size) && size.QuadPart == static_cast<LONGLONG>(self.before.size()),
                      "failed persistence leaves isolated file length unchanged while still locked");
                std::string observed(self.before.size(), '\0'); DWORD read = 0;
                Check(ReadFile(locked, observed.data(), static_cast<DWORD>(observed.size()), &read, nullptr) &&
                      read == observed.size() && observed == self.before,
                      "failed persistence leaves both settings groups byte-identical before unlocking");
                Check(CloseHandle(locked) != FALSE, "release isolated settings lock so the same dialog can retry Save");
            }
            Check(Bytes() == self.before && current.limit == self.usage.limit && current.used == self.usage.used,
                  "rejected Save changes neither settings group nor retained-source accounting");
            SetDlgItemInt(self.dialog, 106, self.next.sourceMiB, FALSE);
        }
        self.stage = self.next.save ? "final-save" : "cancel";
        std::printf("UI case=%u enter %s\n", self.ordinal, self.stage);
        SendMessageW(self.dialog, WM_COMMAND, self.next.save ? IDOK : IDCANCEL, 0);
        std::printf("UI case=%u returned from %s dialogValid=%d\n", self.ordinal, self.stage, IsWindow(self.dialog));
        self.stage = "waiting-modal-return";
        self.busy = false;
    }
    void Run(MMDApp* app) {
        static unsigned sequence = 0; ordinal = ++sequence;
        std::printf("UI case=%u begin record=%d save=%d steps=%u historyMiB=%u sourceMiB=%u invalid=%ls blockedWrite=%d owner=%p\n",
            ordinal, int(next.record), int(next.save), next.steps, next.historyMiB, next.sourceMiB,
            next.invalid ? next.invalid : L"none", int(next.blockedWrite), owner);
        Check(active == nullptr && GetCapture() == nullptr, "settings driver starts without a nested driver or capture");
        active = this;
        Check(SetTimer(owner, 1, 20, Poll) != 0, "start bounded native modal driver");
        Check(system_settings_ui::HandleCommand(app, system_settings_ui::kCommand), "invoke actual system settings command");
        std::printf("UI case=%u HandleCommand returned stage=%s ticks=%u\n", ordinal, stage, ticks);
        KillTimer(owner, 1); active = nullptr;
        Check(acted && found == 1 && !IsWindow(dialog), "actual modal settings dialog completed exactly once");
        const auto after = media::GlobalPictureSourceBudget().Usage();
        Check(after.used == usage.used, "changing preferences preserves all live picture-source charges");
        if (next.save) {
            Preferences(next.record, next.steps, next.historyMiB, next.sourceMiB);
            Check(after.limit == std::uint64_t(next.sourceMiB) * MiB, "Save immediately applies the configured global source limit");
        } else {
            Check(Bytes() == before && after.limit == usage.limit, "Cancel leaves file bytes and active budget unchanged");
        }
        Check(errors == (next.invalid || next.blockedWrite ? 1u : 0u), "only requested validation or persistence warning was displayed");
    }
};
Driver* Driver::active = nullptr;
int shortcutClicks;
LRESULT CALLBACK ShortcutOwner(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR) {
    if(message==WM_COMMAND && LOWORD(wp)==402 && HIWORD(wp)==BN_CLICKED) ++shortcutClicks;
    return DefSubclassProc(window,message,wp,lp);
}
bool saveShortcutEdit = false;
unsigned editorTicks = 0;
constexpr WORD altRight = MAKEWORD(VK_RBUTTON, HOTKEYF_ALT);
constexpr WORD ctrlRight = MAKEWORD(VK_RBUTTON, HOTKEYF_CONTROL);
std::size_t SurfacePickRow() {
    const auto& actions = shortcut_settings::EditableActions();
    for (std::size_t i = 0; i < actions.size(); ++i)
        if (std::strcmp(actions[i].id, "viewport.surfacePick") == 0) return i;
    Check(false, "surface pick is an editable action");
    return actions.size();
}
VOID CALLBACK EditShortcut(HWND, UINT, UINT_PTR timer, DWORD) {
    Check(++editorTicks < 150, "shortcut editor opens within timeout");
    HWND dialog = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND candidate, LPARAM out) -> BOOL {
        if (GetWindow(candidate,GW_OWNER)!=owner || !GetDlgItem(candidate,101) || !GetDlgItem(candidate,104)) return TRUE;
        *reinterpret_cast<HWND*>(out)=candidate;
        return FALSE;
    },reinterpret_cast<LPARAM>(&dialog));
    if (!dialog) return;
    KillTimer(nullptr,timer);
    const auto list = GetDlgItem(dialog,101);
    const HWND header = ListView_GetHeader(list);
    Check(!IsWindowVisible(dialog) &&
          header != nullptr && Header_GetItemCount(header) == 4 &&
          ListView_GetItemCount(list) == static_cast<int>(shortcut_settings::EditableActions().size()),
          "real hidden 4-column editor lists every rebindable action");
    // Verify row 6 (view.axis) shows the imported F7 key in column 2.
    auto getCell = [&](int row, int col, wchar_t* buf, int cch) {
        LVITEMW item{};
        item.iSubItem = col;
        item.pszText = buf;
        item.cchTextMax = cch;
        SendMessageW(list, LVM_GETITEMTEXTW, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&item));
    };
    wchar_t keyCell[128]{};
    getCell(6, 2, keyCell, 128);
    Check(std::wstring(keyCell) == L"F7", "column 2 presents the imported F7 chord");
    // Trigger recording on row 6 (column 3) via NM_CLICK and send a free key (VK_F6).
    NMITEMACTIVATE click{};
    click.hdr.hwndFrom = list;
    click.hdr.idFrom = 101;
    click.hdr.code = NM_CLICK;
    click.iItem = 6;
    click.iSubItem = 3;
    SendMessageW(dialog, WM_NOTIFY, 101, reinterpret_cast<LPARAM>(&click));
    wchar_t recCell[64]{};
    getCell(6, 3, recCell, 64);
    Check(std::wstring(recCell).find(L"入力待ち") != std::wstring::npos ||
          std::wstring(recCell).find(L"Recording") != std::wstring::npos ||
          std::wstring(recCell).find(L"录制中") != std::wstring::npos,
          "clicking Record switches column 3 into recording state");
    // Unresolvable VK_PROCESSKEY (lParam == 0) is ignored without binding VK 229 or aborting recording.
    PostMessageW(dialog, WM_KEYDOWN, VK_PROCESSKEY, 0);
    MSG pumped{};
    while (PeekMessageW(&pumped, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&pumped);
        DispatchMessageW(&pumped);
    }
    getCell(6, 2, keyCell, 128);
    Check(std::wstring(keyCell) == L"F7", "unresolvable VK_PROCESSKEY does not bind VK 229");
    // VK_PROCESSKEY carrying the physical scan code of 'S' with Ctrl+Shift resolves to Ctrl+Shift+S.
    {
        BYTE savedKb[256]{}, csKb[256]{};
        Check(GetKeyboardState(savedKb) != FALSE, "save keyboard state before IME capture");
        csKb[VK_CONTROL] = 0x80;
        csKb[VK_SHIFT] = 0x80;
        Check(SetKeyboardState(csKb) != FALSE, "hold Ctrl+Shift for IME capture");
        const LPARAM scanS = static_cast<LPARAM>(MapVirtualKeyW('S', MAPVK_VK_TO_VSC)) << 16;
        PostMessageW(dialog, WM_KEYDOWN, VK_PROCESSKEY, scanS);
        while (PeekMessageW(&pumped, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&pumped);
            DispatchMessageW(&pumped);
        }
        Check(SetKeyboardState(savedKb) != FALSE, "restore keyboard state after IME capture");
    }
    getCell(6, 2, keyCell, 128);
    Check(std::wstring(keyCell) == L"Ctrl+Shift+S", "IME VK_PROCESSKEY resolves via scan code to Ctrl+Shift+S");
    // Re-enter recording on row 6 and capture F6 as originally expected.
    SendMessageW(dialog, WM_NOTIFY, 101, reinterpret_cast<LPARAM>(&click));
    PostMessageW(dialog, WM_KEYDOWN, VK_F6, 0);
    while (PeekMessageW(&pumped, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&pumped);
        DispatchMessageW(&pumped);
    }
    getCell(6, 2, keyCell, 128);
    Check(std::wstring(keyCell) == L"F6", "live recorder captures F6 into row 6");

    // Verify conflict detection rejects F8+Left click on surfacePick while F8 is bound to view.front.
    const int pickRow = static_cast<int>(SurfacePickRow());
    click.iItem = pickRow;
    click.iSubItem = 3;
    SendMessageW(dialog, WM_NOTIFY, 101, reinterpret_cast<LPARAM>(&click));
    BYTE savedKb[256]{}, f8Kb[256]{};
    Check(GetKeyboardState(savedKb) != FALSE, "save keyboard state before conflict capture");
    f8Kb[VK_F8] = 0x80;
    Check(SetKeyboardState(f8Kb) != FALSE, "hold F8 for conflict capture");
    PostMessageW(dialog, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    while (PeekMessageW(&pumped, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&pumped);
        DispatchMessageW(&pumped);
    }
    Check(SetKeyboardState(savedKb) != FALSE, "restore keyboard state after conflict capture");
    wchar_t hint[256]{};
    GetDlgItemTextW(dialog, 112, hint, 256);
    Check(std::wstring(hint).find(shortcut_settings::EditableActions()[0].label[0]) != std::wstring::npos,
          "F8+click names the existing F8 front view action before saving");

    // Now record Ctrl+Right click into viewport.surfacePick.
    click.iItem = pickRow;
    click.iSubItem = 3;
    SendMessageW(dialog, WM_NOTIFY, 101, reinterpret_cast<LPARAM>(&click));
    BYTE ctrlKb[256]{};
    ctrlKb[VK_CONTROL] = 0x80;
    Check(SetKeyboardState(ctrlKb) != FALSE, "hold Ctrl for mouse capture");
    PostMessageW(dialog, WM_RBUTTONDOWN, MK_RBUTTON, 0);
    while (PeekMessageW(&pumped, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&pumped);
        DispatchMessageW(&pumped);
    }
    Check(SetKeyboardState(savedKb) != FALSE, "restore keyboard state after Ctrl+Right click");
    getCell(pickRow, 2, keyCell, 128);
    Check(std::wstring(keyCell).find(L"Ctrl+") != std::wstring::npos,
          "live recorder captures Ctrl+Right click on surface pick");
    Check(PostMessageW(dialog,WM_COMMAND,saveShortcutEdit ? IDOK : IDCANCEL,0)!=FALSE,
          "queue editor confirmation through its modal message loop");
}
void ShortcutChecks(const fs::path& directory) {
    const auto profile=directory/L"exported-shortcuts.json";
    Check(shortcut_settings::TransferFile(profile,false),"export default registry");
    auto exported=plugins::Json::Parse(plugins::ReadFile(profile));
    const auto& defaults=exported.At("bindings");
    Check(defaults.object.size()==shortcut_settings::EditableActions().size() &&
          defaults.At("view.front").UInt()==0 && defaults.At("view.axis").UInt()==0 &&
          defaults.At("edit.undo").UInt()==0 && defaults.At("viewport.surfacePick").UInt()==0,
          "default export leaves surface pick and button actions unbound");
    Check(defaults.At("bone.selectChild").UInt()==MAKEWORD(VK_OEM_PLUS,HOTKEYF_CONTROL) &&
          defaults.At("bone.extendChild").UInt()==MAKEWORD(VK_OEM_PLUS,HOTKEYF_CONTROL|HOTKEYF_SHIFT) &&
          defaults.At("bone.selectParent").UInt()==MAKEWORD(VK_OEM_MINUS,HOTKEYF_CONTROL) &&
          defaults.At("bone.extendParent").UInt()==MAKEWORD(VK_OEM_MINUS,HOTKEYF_CONTROL|HOTKEYF_SHIFT),
          "bone hierarchy actions default to Ctrl++/Ctrl+Shift++/Ctrl+-/Ctrl+Shift+-");
    for (const auto& action : shortcut_settings::EditableActions()) {
        for (int lang = 0; lang < 3; ++lang) {
            Check(action.group[lang] && *action.group[lang] &&
                  action.label[lang] && *action.label[lang] &&
                  action.description[lang] && *action.description[lang],
                  "every editable action carries Japanese, English and Chinese name and description");
        }
    }
    Check(shortcut_settings::EditableActions().size() >= 32 &&
          shortcut_settings::FixedShortcuts().size() >= 44,"settings expose the complete keyboard map");
    Check(shortcut_settings::EditableActions()[6].command == 557 &&
          std::string(shortcut_settings::EditableActions()[6].id) == "view.axis",
          "axis action targets the real axis control");
    Check(!shortcut_settings::FixedShortcuts().empty() &&
          std::wstring(shortcut_settings::FixedText(21,1)).find(L"Ctrl+Z") != std::wstring::npos,
          "read-only rows include the fixed undo chord");
    Check(shortcut_settings::ValidSection(R"({"view.front":632})"),"a single function-key binding is accepted");
    Check(shortcut_settings::ValidSection(R"({"view.front":)" + std::to_string(MAKEWORD('K',HOTKEYF_CONTROL|HOTKEYF_SHIFT)) + "}"),
          "arbitrary letter+modifier bindings are now accepted");
    Check(shortcut_settings::ValidSection(R"({"view.front":)" + std::to_string(MAKEWORD(VK_MBUTTON,0)) + "}"),
          "mouse middle click can be bound freely to an action");
    Check(!shortcut_settings::ValidSection(R"({"view.front":)" + std::to_string(MAKEWORD(VK_SHIFT,0)) + "}"),
          "bare modifier key is rejected");
    Check(!shortcut_settings::ValidSection(R"({"view.front":632,"view.back":632})"),"duplicate Ctrl+F9 rejected");
    Check(shortcut_settings::ValidSection(R"({"view.front":583})"),"Ctrl+G is now available under free rebinding");
    Check(!shortcut_settings::ValidSection(R"({"view.front":"118"})"),"incorrect type rejected");
    Check(!shortcut_settings::ValidSection(R"({"viewport.surfacePick":2})"),
          "surface pick cannot take over an unmodified right click");
    Check(!shortcut_settings::ValidSection(R"({"view.front":)" + std::to_string(MAKEWORD(VK_F10,0)) + "}"),
          "bare F10 is reserved for menus");
    Check(!shortcut_settings::ValidSection(R"({"view.front":)" +
                                           std::to_string(MAKEWORD(VK_PROCESSKEY, HOTKEYF_CONTROL | HOTKEYF_SHIFT)) + "}"),
          "IME VK_PROCESSKEY cannot be persisted as a shortcut");
    Check(!shortcut_settings::ValidSection(R"({"view.front":)" + std::to_string(MAKEWORD(VK_PACKET, 0)) + "}"),
          "synthetic VK_PACKET cannot be persisted as a shortcut");
    Check(shortcut_settings::ChordText(MAKEWORD(VK_SNAPSHOT, HOTKEYF_CONTROL)) == L"Ctrl+PrintScreen" &&
          shortcut_settings::ChordText(MAKEWORD(VK_PAUSE, 0)) == L"Pause",
          "special non-scan-mapped keys format with readable names");
    const auto f8Left = std::to_string(MAKEWORD(VK_LBUTTON,VK_F8));
    Check(!shortcut_settings::ValidSection(R"({"view.front":119,"viewport.surfacePick":)" + f8Left + "}"),
          "F8 on key down conflicts with F8 held for a click");
    Check(shortcut_settings::ValidSection(R"({"view.front":631,"viewport.surfacePick":)" + f8Left + "}"),
          "Ctrl+F8 and unmodified F8 held for a click remain distinct");
    Check(!shortcut_settings::ValidSection(R"({"viewport.surfacePick":)" +
          std::to_string(MAKEWORD(VK_RBUTTON,VK_F8)) + "}"), "function key requires left click");
    Check(!shortcut_settings::ValidSection(R"({"viewport.surfacePick":)" +
          std::to_string(MAKEWORD(VK_LBUTTON,VK_F10)) + "}"), "F10 is reserved for menus");
    Check(system_settings::WriteSection("shortcuts",R"({"futureField":{"preserve":42}})")==system_settings::Result::Ok,
          "seed a forward-compatible section member");
    auto write=[&](const char* json) {
        std::ofstream stream(profile,std::ios::binary|std::ios::trunc);stream<<json;stream.close();Check(stream.good(),"write input profile");
    };
    write(R"({"format":"mms-shortcuts","version":1,"bindings":{"view.front":119,"view.axis":118}})");
    Check(shortcut_settings::TransferFile(profile,true),"import two distinct assignments");
    Check(shortcut_settings::SurfacePickChord() == 0 &&
          shortcut_settings::EditableText(SurfacePickRow(),1).find(L"Not set") != std::wstring::npos,
          "profiles predating surface pick default to unset");
    Check(Section("shortcuts").At("futureField").At("preserve").UInt()==42,"preserve unknown local members");
    auto before=Bytes();
    write(R"({"format":"mms-shortcuts","version":1,"bindings":{"view.front":119,"view.back":119}})");
    Check(!shortcut_settings::TransferFile(profile,true) && Bytes()==before,"conflicting import preserves all settings");
    Check(!shortcut_settings::TransferFile(settingsPath,false) && Bytes()==before,"cannot overwrite live settings by exporting a profile");
    Check(shortcut_settings::TransferFile(profile,false) && shortcut_settings::TransferFile(profile,true),"export and reimport current assignments");
    auto view=std::make_unique<MMDApp>();view->Hwnd()=CreateWindowExW(0,L"STATIC",L"",0,0,0,50,50,HWND_MESSAGE,nullptr,nullptr,nullptr);
    HWND window=view->MainWindow();
    Check(window && SetWindowSubclass(window,ShortcutOwner,1,0),"hidden owner observes actual commands");
    HWND front=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|BS_PUSHBUTTON,0,0,12,12,window,reinterpret_cast<HMENU>(402),nullptr,nullptr);
    Check(front!=nullptr,"actual view command target exists");
    BYTE saved[256]{},test[256]{};Check(GetKeyboardState(saved) && SetKeyboardState(test),"thread-local keyboard modifiers");
    MSG msg{};msg.hwnd=window;msg.message=WM_KEYDOWN;msg.wParam=VK_F7;
    Check(!shortcut_settings::Handle(view.get(),msg) && !shortcutClicks,"unavailable action is neither consumed nor executed");
    msg.wParam=VK_F8;Check(shortcut_settings::Handle(view.get(),msg) && shortcutClicks==1,"configured view action dispatches its button once");
    msg.wParam=VK_PROCESSKEY;msg.lParam=static_cast<LPARAM>(MapVirtualKeyW(VK_F8, MAPVK_VK_TO_VSC))<<16;
    Check(shortcut_settings::Handle(view.get(),msg) && shortcutClicks==2,"IME VK_PROCESSKEY dispatches configured action via scan code");
    msg.wParam=VK_F8;msg.lParam=(1LL<<30);Check(!shortcut_settings::Handle(view.get(),msg) && shortcutClicks==2,"key repeat does not issue another command");
    msg.lParam=0;EnableWindow(front,FALSE);Check(!shortcut_settings::Handle(view.get(),msg),"disabled action stays unavailable");
    // Rebinding a legacy polled chord (such as Shift+V -> viewport.toggleAxisGuide)
    // must suppress the legacy polled key so Shift+V does not also hide models.
    {
        const WORD shiftV = MAKEWORD('V', HOTKEYF_SHIFT);
        const std::string shiftVJson =
            "{\"format\":\"mms-shortcuts\",\"version\":1,\"bindings\":{\"viewport.toggleAxisGuide\":" +
            std::to_string(shiftV) + "}}\n";
        write(shiftVJson.c_str());
        Check(shortcut_settings::TransferFile(profile, true), "import Shift+V axis-guide shortcut");
        shortcut_settings::Reload();
        Check(shortcut_settings::MatchesKeyboardBinding('V', HOTKEYF_SHIFT) &&
                  !shortcut_settings::MatchesKeyboardBinding('V', 0),
              "MatchesKeyboardBinding matches Shift+V only");
        unsigned char polledKeys[256]{};
        polledKeys[VK_SHIFT] = 0x80;
        polledKeys['V'] = 0x80;
        SetPolledKeyStateForTests(polledKeys);
        Check(ConsumeSuppressedPolledKey(view.get(), 'V', true, false),
              "pre-WM_KEYDOWN poll yields bound Shift+V chord");
        Check(ConsumeSuppressedPolledKey(view.get(), 'V', true, false),
              "bound Shift+V stays suppressed while held");
        Check(!ConsumeSuppressedPolledKey(view.get(), 'V', false, false),
              "releasing V clears pre-WM_KEYDOWN suppression");
        polledKeys[VK_SHIFT] = 0;
        SetPolledKeyStateForTests(polledKeys);
        Check(!ConsumeSuppressedPolledKey(view.get(), 'V', true, false),
              "unbound plain V is not suppressed");
        ClearPolledKeyStateForTests();
        // Also verify WM_KEYDOWN Handle path suppresses polled V until release.
        BYTE shiftOnly[256]{};
        shiftOnly[VK_SHIFT] = 0x80;
        Check(SetKeyboardState(shiftOnly) != FALSE, "set Shift modifier for WM_KEYDOWN test");
        MSG shiftVMsg{};
        shiftVMsg.hwnd = window;
        shiftVMsg.message = WM_KEYDOWN;
        shiftVMsg.wParam = 'V';
        Check(shortcut_settings::Handle(view.get(), shiftVMsg),
              "Shift+V axis-guide shortcut dispatches via Handle");
        Check(view->PolledKeys().IsKeySuppressed('V'),
              "Handle marks V suppressed in polled input until release");
        Check(ConsumeSuppressedPolledKey(view.get(), 'V', true, false),
              "polled V stays suppressed right after Handle");
        Check(!ConsumeSuppressedPolledKey(view.get(), 'V', false, false) &&
                  !view->PolledKeys().IsKeySuppressed('V'),
              "releasing V clears Handle suppression");
        // Restore previous shortcuts for the remaining editor checks.
        write(R"({"format":"mms-shortcuts","version":1,"bindings":{"view.front":119,"view.axis":118}})");
        Check(shortcut_settings::TransferFile(profile, true), "restore test shortcut bindings");
        shortcut_settings::Reload();
    }
    Check(SetKeyboardState(saved)!=FALSE,"restore only the test thread keyboard state");
    owner=window;
    const auto guard=SetWindowsHookExW(WH_CBT,Guard,nullptr,GetCurrentThreadId());
    Check(guard!=nullptr,"guard the real shortcut editor against activation");
    for (bool save : {false,true}) {
        saveShortcutEdit=save;editorTicks=0;
        auto timer=SetTimer(nullptr,0,30,EditShortcut);
        Check(timer!=0,"schedule editor input on test thread");
        std::printf("shortcut editor begin save=%d\n",save);
        shortcut_settings::Show(view.get(),window);
        std::printf("shortcut editor closed save=%d\n",save);
        KillTimer(nullptr,timer);
        Check(Section("shortcuts").At("view.axis").UInt()==(save ? VK_F6 : VK_F7),
              "save persists the edit and cancel discards it");
        const auto expected = save ? ctrlRight : 0;
        Check(Section("shortcuts").At("viewport.surfacePick").UInt() == expected &&
              shortcut_settings::SurfacePickChord() == expected,
              "save and cancel keep the active surface pick chord in sync with disk");
        shortcut_settings::Reload();
        Check(shortcut_settings::SurfacePickChord() == expected &&
              shortcut_settings::EditableText(SurfacePickRow(),1).find(save ? L"Ctrl+Right click" : L"Not set") != std::wstring::npos,
              "reloading restores the saved surface pick chord and its settings row");
        std::printf("shortcut editor verified save=%d\n",save);
    }
    UnhookWindowsHookEx(guard);
    std::puts("shortcut editor guard removed");
    RemoveWindowSubclass(window,ShortcutOwner,1);
    DestroyWindow(window);
    Check(shortcut_settings::TransferFile(profile,false) &&
          plugins::Json::Parse(plugins::ReadFile(profile)).At("bindings").At("viewport.surfacePick").UInt() == ctrlRight,
          "export includes the replacement surface pick chord");
    Check(system_settings::WriteSection("shortcuts",R"({"viewport.surfacePick":1026})") == system_settings::Result::Ok,
          "restore Alt+right click in the isolated section before reimport");
    shortcut_settings::Reload();
    Check(shortcut_settings::SurfacePickChord() == altRight && shortcut_settings::TransferFile(profile,true) &&
          shortcut_settings::SurfacePickChord() == ctrlRight,
          "import immediately reinstates the exported mouse chord");
    before = Bytes();
    write(R"({"format":"mms-shortcuts","version":1,"bindings":{"viewport.surfacePick":2}})");
    Check(!shortcut_settings::TransferFile(profile,true) && Bytes() == before &&
          shortcut_settings::SurfacePickChord() == ctrlRight,
          "invalid surface pick import leaves both disk and the active chord untouched");
    write(R"({"format":"mms-shortcuts","version":1,"bindings":{"viewport.surfacePick":30465}})");
    Check(shortcut_settings::TransferFile(profile,true), "replace the F8 action with F8 plus left click");
    test[VK_F8] = 0x80;
    Check(GetKeyboardState(saved) && SetKeyboardState(test), "hold F8 on this thread");
    msg.message = WM_KEYDOWN; msg.wParam = VK_F8; msg.lParam = 0;
    shortcut_settings::ObserveFunctionKey(msg, true);
    Check(!shortcut_settings::MatchesSurfacePick(VK_LBUTTON,MK_LBUTTON),
          "a plugin that handled F8 owns that press");
    msg.lParam = 1LL << 30;
    shortcut_settings::ObserveFunctionKey(msg, false);
    Check(!shortcut_settings::MatchesSurfacePick(VK_LBUTTON,MK_LBUTTON), "repeat cannot reclaim F8");
    msg.lParam = 0;
    shortcut_settings::ObserveFunctionKey(msg, false);
    Check(shortcut_settings::MatchesSurfacePick(VK_LBUTTON,MK_LBUTTON) &&
          !shortcut_settings::MatchesSurfacePick(VK_LBUTTON,MK_LBUTTON|MK_CONTROL),
          "a new F8 press matches only an unmodified left click");
    Check(SetKeyboardState(saved) != FALSE, "restore thread keyboard state after F8");
    std::printf("PASS shortcuts %u checks\n",checks);
}

}

#include "settings_center_checks.inc"
int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const bool shortcuts=argc==3 && !std::wcscmp(argv[1],L"--shortcuts");
    Check(argc == 3 && (shortcuts || !std::wcscmp(argv[1], L"--isolated")), "explicit isolated EXE directory is required");
    wchar_t module[32768]{};
    const auto length = GetModuleFileNameW(nullptr, module, 32768);
    Check(length && length < 32768, "resolve actual test executable");
    const auto directory = fs::canonical(fs::path(module).parent_path());
    Check(fs::equivalent(directory, fs::canonical(argv[2])), "test runs inside the explicitly supplied isolated installation");
    settingsPath = system_settings::Path();
    Check(settingsPath == directory / L"data" / L"settings.json" && !fs::exists(settingsPath.parent_path()),
          "refuse any preexisting data before creating isolated settings");
    if(shortcuts){ShortcutChecks(directory);return 0;}
    Check(system_settings::WriteSection("history", "{\"recordAdjustments\":false,\"steps\":32,\"memoryMiB\":64,\"futureHistory\":{\"keep\":17}}") == system_settings::Result::Ok &&
          system_settings::WriteSection("resources", "{\"backgroundPictureSourcesMiB\":128,\"futureResource\":{\"keep\":23}}") == system_settings::Result::Ok &&
          system_settings::WriteSection("settingsUiSentinel", "{\"keep\":31}") == system_settings::Result::Ok,
          "seed disposable settings with both groups and unknown fields");
    const auto bitmap = settingsPath.parent_path() / L"settings-ui-source.bmp";
    BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
    info.biSize = sizeof(info); info.biWidth = info.biHeight = 8; info.biPlanes = 1; info.biBitCount = 24; info.biSizeImage = 8 * 8 * 3;
    file.bfType = 0x4d42; file.bfOffBits = sizeof(file) + sizeof(info); file.bfSize = file.bfOffBits + info.biSizeImage;
    { std::ofstream output(bitmap, std::ios::binary); const std::array<char, 8 * 8 * 3> pixels{};
      output.write(reinterpret_cast<const char*>(&file), sizeof(file)); output.write(reinterpret_cast<const char*>(&info), sizeof(info));
      output.write(pixels.data(), pixels.size()); output.close(); Check(bool(output), "write only owned tiny BMP source"); }
    auto& budget = media::GlobalPictureSourceBudget(); const auto originalBudget = budget.Usage();
    budget.Configure(128 * MiB);
    media::BackgroundPictureSourcePtr source;
    Check(media::CaptureBackgroundPictureSource(bitmap.c_str(), MiB, budget, source) == media::PictureSourceResult::Ok && source,
          "hold a real source lease across settings UI edits");
    const auto* bytes = source->Data(); const auto retained = source->RetainedBytes();
    Check(budget.Usage().used == originalBudget.used + retained, "source lease is charged to the actual global budget");
    // This isolated EXE has no v6 activation manifest. EDIT/BUTTON are native
    // standard classes; use the same compatible common-control initialization
    // as the independent scene-history UI fixture, without requiring v6.
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_WIN95_CLASSES};
    Check(InitCommonControlsEx(&common) != FALSE, "initialize native controls");
    owner = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW, L"STATIC", L"Settings test owner", WS_POPUP,
        -32000, -32000, 600, 500, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(owner && !IsWindowVisible(owner), "create hidden owner without desktop input changes");
    auto app = std::make_unique<MMDApp>(); std::memset(&app->state, 0, sizeof(app->state)); app->Hwnd() = owner; app->EnglishUI() = 1;
    Check(plugins::NativeHistory(app.get()) == nullptr && app->Renderer() == nullptr,
          "exercise actual no-runtime settings path without a renderer or fabricated history");
    HHOOK hook = SetWindowsHookExW(WH_CBT, Guard, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "install current-thread hidden modal guard");
    SettingsCenterChecks();
    for (const auto scenario : {Scenario{true, true, 37, 96, 48}, Scenario{false, false, 9, 32, 256},
                               Scenario{false, true, 7, 32, 16}, Scenario{true, true, 41, 128, 4096},
                               Scenario{false, true, 11, 48, 32, L"15"}, Scenario{true, true, 19, 80, 64, L"4097"},
                               Scenario{false, true, 23, 96, 96, nullptr, true}}) {
        Driver driver(scenario); driver.Run(app.get());
        Check(source->Data() == bytes && source->RetainedBytes() == retained,
              "saving or cancelling preferences never replaces the retained source");
    }
    Check(UnhookWindowsHookEx(hook) != FALSE, "remove owned modal guard");
    Check(DestroyWindow(owner) != FALSE, "destroy hidden owner"); app->Hwnd() = nullptr; owner = nullptr;
    source.reset(); Check(budget.Usage().used == originalBudget.used, "final source release returns its charge"); budget.Configure(originalBudget.limit);
    Unknowns();
    Check(DeleteFileW(bitmap.c_str()) && DeleteFileW(settingsPath.c_str()) &&
          DeleteFileW((settingsPath.wstring() + L".lock").c_str()) && RemoveDirectoryW(settingsPath.parent_path().c_str()),
          "remove only new fixture files and their now-empty data directory");
    std::printf("PASS system settings UI picture budget: %u checks; real hidden dialog, no history runtime\n", checks);
}
