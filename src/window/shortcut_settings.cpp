#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "../app/settings_json.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <array>
#include <optional>
#include <fstream>
#include <stdexcept>

namespace mikumikustudio::shortcut_settings {
namespace {
struct Entry {
    const char *id;
    int command;
    const wchar_t *labels[3];
};
constexpr Entry commands[]{
    {"view.front", 402, {L"正面", L"Front view", L"正面"}},
    {"view.back", 403, {L"背面", L"Back view", L"背面"}},
    {"view.top", 404, {L"上面", L"Top view", L"上面"}},
    {"view.left", 405, {L"左面", L"Left view", L"左面"}},
    {"view.right", 406, {L"右面", L"Right view", L"右面"}},
    {"view.bottom", 407, {L"下面", L"Bottom view", L"下面"}},
    {"viewport.toggleAxisGuide",
     0,
     {L"显示／隐藏坐标轴辅助线（已预留）", L"Show / hide axis guide (reserved)", L"軸ガイド表示切替（予約）"}}};
using Bindings = std::array<WORD, std::size(commands)>;
using Result = system_settings::Result;
constexpr Bindings defaults{0, 0, 0, 0, 0, 0, MAKEWORD(VK_F9, HOTKEYF_CONTROL)};
struct Config {
    Bindings bindings = defaults;
    std::optional<std::string> original;
};
std::optional<Bindings> cached;
const wchar_t *Label(int lang, const wchar_t *zh, const wchar_t *en, const wchar_t *ja) {
    return lang == 2 ? zh : lang == 1 ? en : ja;
}
void Error(HWND owner, int lang, const wchar_t *zh, const wchar_t *en, const wchar_t *ja) {
    MessageBoxW(owner, Label(lang, zh, en, ja), Label(lang, L"快捷键", L"Shortcuts", L"ショートカット"),
                MB_OK | MB_ICONWARNING);
}
// Letter keys and the numeric keypad are polled independently by the legacy
// input pump. Its handlers cannot be suppressed by consuming a WM_KEYDOWN.
bool Supported(unsigned chord) {
    if (!chord)
        return true;
    const auto key = LOBYTE(chord);
    return chord <= 0xffff && !(HIBYTE(chord) & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL)) && key >= VK_F1 &&
           key <= VK_F24 && !(key == VK_F10 && !HIBYTE(chord));
}
Bindings Decode(const plugins::Json &obj) {
    if (obj.kind != plugins::Json::Object)
        throw std::invalid_argument("bindings");
    Bindings result = defaults;
    for (size_t i = 0; i < result.size(); ++i) {
        const auto it = obj.object.find(commands[i].id);
        if (it == obj.object.end())
            continue;
        const auto value = it->second.UInt();
        if (!Supported(value))
            throw std::invalid_argument("key");
        result[i] = static_cast<WORD>(value);
    }
    for (size_t i = 0; i < result.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (result[i] && result[i] == result[j])
                throw std::invalid_argument("duplicate");
    return result;
}
Config Read() {
    std::string text;
    const auto status = system_settings::ReadSection("shortcuts", text);
    if (status == Result::Missing)
        return {};
    if (status != Result::Ok)
        throw std::runtime_error("read");
    return {Decode(plugins::Json::Parse(text)), text};
}
std::string Encode(const Config &config) {
    auto obj = plugins::Json::Parse(config.original.value_or("{}"));
    for (size_t i = 0; i < config.bindings.size(); ++i)
        obj.object[commands[i].id] = plugins::Json::Parse(std::to_string(config.bindings[i]));
    return settings_json::Serialize(obj);
}
void Save(const Config &config, const plugins::Json *imported = nullptr) {
    auto object = plugins::Json::Parse(Encode(config));
    if (imported) {
        for (const auto &field : imported->object)
            object.object[field.first] = field.second;
    }
    const auto result = system_settings::CompareExchangeSection(
        "shortcuts", config.original ? &*config.original : nullptr, settings_json::Serialize(object));
    if (result != Result::Ok)
        throw std::runtime_error("write");
    cached = config.bindings;
}

struct Editor {
    int lang;
    Config config;
    int selected = 0;
};
constexpr int actions = 101, binding = 102;
INT_PTR CALLBACK Dialog(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *s = reinterpret_cast<Editor *>(GetWindowLongPtrW(w, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        s = reinterpret_cast<Editor *>(lp);
        SetWindowLongPtrW(w, DWLP_USER, reinterpret_cast<LONG_PTR>(s));
        const int l = s->lang;
        SetWindowTextW(w, Label(l, L"快捷键设置", L"Keyboard shortcuts", L"ショートカット設定"));
        auto add = [&](const wchar_t *cls, const wchar_t *caption, DWORD style, int id, int x, int y, int width,
                       int height) {
            RECT rect{x, y, x + width, y + height};
            MapDialogRect(w, &rect);
            auto control = CreateWindowExW(0, cls, caption, WS_CHILD | WS_VISIBLE | style, rect.left, rect.top,
                                           rect.right - rect.left, rect.bottom - rect.top, w,
                                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                           GetModuleHandleW(nullptr), nullptr);
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            return control;
        };
        add(L"STATIC", Label(l, L"操作(&A)", L"&Action", L"操作(&A)"), 0, -1, 8, 9, 50, 13);
        auto combo = add(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, actions, 60, 7, 185, 135);
        for (const auto &cmd : commands)
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(cmd.labels[l == 2 ? 0 : l == 1 ? 1 : 2]));
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        add(L"STATIC", Label(l, L"快捷键(&K)", L"Shor&tcut", L"キー(&K)"), 0, -1, 8, 33, 50, 13);
        auto hotkey = add(HOTKEY_CLASSW, L"", WS_TABSTOP | WS_BORDER, binding, 60, 31, 185, 16);
        SendMessageW(hotkey, HKM_SETHOTKEY, s->config.bindings[0], 0);
        add(L"STATIC",
            Label(l, L"支持 F1～F24，可组合 Ctrl、Shift。退格清除。",
                  L"Use F1–F24 with optional Ctrl or Shift. Backspace clears.",
                  L"F1～F24 と Ctrl・Shift を組み合わせられます。Backspace で解除。"),
            0, -1, 8, 55, 237, 25);
        add(L"BUTTON", Label(l, L"保存", L"Save", L"保存"), WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 140, 87, 48, 15);
        add(L"BUTTON", Label(l, L"取消", L"Cancel", L"キャンセル"), WS_TABSTOP, IDCANCEL, 196, 87, 49, 15);
        return TRUE;
    }
    if (!s)
        return FALSE;
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(w, IDCANCEL);
        return TRUE;
    }
    if (msg != WM_COMMAND)
        return FALSE;
    const bool switching = LOWORD(wp) == actions && HIWORD(wp) == CBN_SELCHANGE;
    if (!switching && LOWORD(wp) != IDOK)
        return FALSE;
    const auto key = static_cast<WORD>(SendDlgItemMessageW(w, binding, HKM_GETHOTKEY, 0, 0));
    bool valid = Supported(key);
    for (size_t i = 0; i < s->config.bindings.size(); ++i)
        if (i != static_cast<size_t>(s->selected) && key && s->config.bindings[i] == key)
            valid = false;
    if (!valid) {
        Error(w, s->lang, L"此组合已占用或不受支持。", L"This shortcut is in use or unsupported.",
              L"このキーは使用中か、設定できません。");
        SendDlgItemMessageW(w, actions, CB_SETCURSEL, s->selected, 0);
        SetFocus(GetDlgItem(w, binding));
        return TRUE;
    }
    s->config.bindings[s->selected] = key;
    if (switching) {
        s->selected = static_cast<int>(SendDlgItemMessageW(w, actions, CB_GETCURSEL, 0, 0));
        SendDlgItemMessageW(w, binding, HKM_SETHOTKEY, s->config.bindings[s->selected], 0);
    } else {
        try {
            Save(s->config);
            EndDialog(w, IDOK);
        } catch (...) {
            Error(w, s->lang, L"保存失败。请重新打开设置后重试。",
                  L"Could not save. Reopen settings and try again.", L"保存できません。設定を開き直してください。");
        }
    }
    return TRUE;
}
void ExportFile(const std::filesystem::path &target, const std::string &text) {
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(target.parent_path().c_str(), L"mks", 0, temporary))
        throw std::runtime_error("temporary");
    try {
        std::ofstream out(std::filesystem::path(temporary), std::ios::binary | std::ios::trunc);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << text;
        out.close();
        if (!MoveFileExW(temporary, target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("publish");
    } catch (...) {
        DeleteFileW(temporary);
        throw;
    }
}
}
void Reload() {
    cached.reset();
}
bool ValidSection(std::string_view json) {
    try {
        Decode(plugins::Json::Parse(json));
        return true;
    } catch (...) {
        return false;
    }
}
void Show(MMDApp *app, HWND owner) {
    try {
        Editor state{app->EnglishUI(), Read()};
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_HOTKEY_CLASS};
        InitCommonControlsEx(&controls);
        struct {
            DLGTEMPLATE dialog;
            WORD menu, cls, title;
        } layout{};
        layout.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
        layout.dialog.cx = 254;
        layout.dialog.cy = 110;
        if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, owner, Dialog,
                                    reinterpret_cast<LPARAM>(&state)) == -1)
            throw std::runtime_error("dialog");
    } catch (...) {
        Error(owner, app->EnglishUI(), L"无法读取快捷键设置。", L"Could not open keyboard settings.",
              L"ショートカット設定を開けません。");
    }
}
void Transfer(MMDApp *app, HWND owner, bool importing) {
    const int l = app->EnglishUI();
    wchar_t path[32768]{};
    if (!importing)
        wcscpy_s(path, L"MMS-shortcuts.json");
    OPENFILENAMEW file{sizeof(file)};
    file.hwndOwner = owner;
    file.lpstrFile = path;
    file.nMaxFile = std::size(path);
    file.lpstrFilter = L"JSON (*.json)\0*.json\0";
    file.lpstrDefExt = L"json";
    file.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (importing ? OFN_FILEMUSTEXIST : OFN_OVERWRITEPROMPT);
    if (!(importing ? GetOpenFileNameW(&file) : GetSaveFileNameW(&file)))
        return;
    if (!TransferFile(path, importing))
        Error(owner, l, L"配置读写失败。请检查文件格式、按键冲突及写入权限。",
              L"Transfer failed. Check the file format, shortcut conflicts and write access.",
              L"入出力できません。形式・キーの重複・アクセス権を確認してください。");
}
bool TransferFile(const std::filesystem::path &path, bool importing) {
    try {
        const auto live = system_settings::Path();
        std::error_code ec;
        if (path.lexically_normal() == live.lexically_normal() || std::filesystem::equivalent(path, live, ec))
            return false;
        auto current = Read();
        if (importing) {
            auto document = plugins::Json::Parse(plugins::ReadFile(path, 65536));
            if (document.At("format").String() != "mms-shortcuts" || document.At("version").UInt() != 1)
                throw std::invalid_argument("format");
            current.bindings = Decode(document.At("bindings"));
            Save(current, &document.At("bindings"));
        } else
            ExportFile(path, "{\"format\":\"mms-shortcuts\",\"version\":1,\"bindings\":" + Encode(current) + "}\n");
        return true;
    } catch (...) {
        return false;
    }
}
bool Handle(MMDApp *app, const MSG &msg) {
    if (msg.message != WM_KEYDOWN || msg.wParam < VK_F1 || msg.wParam > VK_F24 || (msg.lParam & (1LL << 30)))
        return false;
    HWND main = app->MainWindow(), floating = app->FloatingWindow();
    if (msg.hwnd != main && !IsChild(main, msg.hwnd) &&
        (!floating || (msg.hwnd != floating && !IsChild(floating, msg.hwnd))))
        return false;
    if (!IsWindowEnabled(main) || (GetKeyState(VK_MENU) & 0x8000))
        return false;
    wchar_t cls[32]{};
    GetClassNameW(msg.hwnd, cls, std::size(cls));
    if (!_wcsicmp(cls, L"EDIT") || !_wcsnicmp(cls, L"RICHEDIT", 8) || !_wcsicmp(cls, L"COMBOBOX"))
        return false;
    try {
        if (!cached)
            cached = Read().bindings;
    } catch (...) {
        return false;
    }
    BYTE mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        mods |= HOTKEYF_CONTROL;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        mods |= HOTKEYF_SHIFT;
    const auto chord = MAKEWORD(msg.wParam, mods);
    for (size_t i = 0; i < cached->size(); ++i) {
        if ((*cached)[i] != chord || !commands[i].command)
            continue;
        auto button = GetDlgItem(main, commands[i].command);
        if (!button || !IsWindowEnabled(button))
            return false;
        SendMessageW(button, BM_CLICK, 0, 0);
        return true;
    }
    return false;
}
}
