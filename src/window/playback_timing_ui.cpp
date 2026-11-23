#include "playback_timing_ui.hpp"
#include "physics_settings_controls.hpp"
#include "../plugins/physics_solver_registry.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikumikustudio/frame_limits.hpp"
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
constexpr int kEngine = 3706;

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
    MMDApp& app;
    bool physics;
    physics_settings_controls::Editor controls;
    std::vector<EngineChoice> engines;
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
    if (!build_profile::original)
        add(L"Bullet 3", {physics_backend::Engine::Bullet3}, builtin == physics_backend::Engine::Bullet3);
    add(L"Bullet 2.75", {physics_backend::Engine::Bullet275}, builtin == physics_backend::Engine::Bullet275);
    if (!build_profile::original) {
        const auto active = physics_solver::Active();
        for (const auto& solver : physics_solver::Choices())
            add(solver.name.c_str(), {builtin, solver.handle}, solver.handle == active);
    }
}

void Control(HWND dialog, const wchar_t* type, const wchar_t* text, DWORD style,
             int id, int x, int y, int width, int height, DWORD exStyle = 0) {
    RECT rect{x, y, x + width, y + height};
    MapDialogRect(dialog, &rect);
    const HWND control = CreateWindowExW(exStyle, type, text, WS_CHILD | WS_VISIBLE | style,
        rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, SendMessageW(dialog, WM_GETFONT, 0, 0), FALSE);
}

void Edit(HWND dialog, int id, const wchar_t* label, const wchar_t* value, int y, bool integer) {
    Control(dialog, L"STATIC", label, SS_LEFT, -1, 10, y + 2, 135, 12);
    Control(dialog, L"EDIT", value, WS_TABSTOP | ES_AUTOHSCROLL | (integer ? ES_NUMBER : 0),
            id, 149, y, 61, 14, WS_EX_CLIENTEDGE);
    SendDlgItemMessageW(dialog, id, EM_SETLIMITTEXT, 32, 0);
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
    if (engine.solver) {
        const auto result = physics_solver::SelectFromHost(engine.solver);
        if (result == MMS_E_NOT_FOUND) {
            FillEngines(window, dialog);
            MessageBoxW(window, Tr(dialog.app, {L"该物理引擎已卸载，请重新选择。",
                L"The physics engine was unloaded. Choose another engine.", L"物理エンジンがアンロードされました。選び直してください。"}),
                Tr(dialog.app, kPhysicsTitle), MB_OK | MB_ICONWARNING);
            SetFocus(GetDlgItem(window, kEngine));
        }
        if (result != MMS_OK) return false;
    } else {
        physics_backend::Select(engine.builtin);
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
        Control(window,L"STATIC",Tr(app,{L"物理引擎",L"Physics engine",L"物理エンジン"}),
                SS_LEFT,-1,10,13,133,14);
        Control(window,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,
                kEngine,146,10,224,60);
        FillEngines(window, dialog);
        dialog.controls.Create(window,app.EnglishUI(),10,35,360,physical,true);
    } else {
        Edit(window, kFps, Tr(app, {L"播放帧率（FPS）", L"Playback frame rate (FPS)", L"再生フレームレート（FPS）"}),
             std::to_wstring(settings.playbackFps).c_str(), 10, true);
    }
    const int buttonY = dialog.physics ? 145 : 33;
    if (dialog.physics) {
        Control(window, L"BUTTON", Tr(app, {L"恢复默认", L"Restore defaults", L"既定値に戻す"}),
                WS_TABSTOP | BS_PUSHBUTTON, kResetPhysics, 10, buttonY, 86, 15);
    }
    Control(window, L"BUTTON", Tr(app, {L"确定", L"OK", L"OK"}),
            WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, dialog.physics ? 262 : 102, buttonY, 50, 15);
    Control(window, L"BUTTON", Tr(app, {L"取消", L"Cancel", L"キャンセル"}),
            WS_TABSTOP | BS_PUSHBUTTON, IDCANCEL, dialog.physics ? 320 : 160, buttonY, 50, 15);
    SendMessageW(window, DM_SETDEFID, IDOK, 0);
}

INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lParam);
        Init(window, *reinterpret_cast<Dialog*>(lParam));
        return TRUE;
    }
    auto* dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!dialog) return FALSE;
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
    layout.cx = physics ? 380 : 220;
    layout.cy = physics ? 171 : 58;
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
