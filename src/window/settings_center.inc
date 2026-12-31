#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <string>
#include <vector>
#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/default_scene_preset.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "mikumikustudio/skinning_menu.hpp"
#include "mikumikustudio/antialias.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "cache_manager_dialog.hpp"
#include "ui_language_settings.hpp"

namespace mikumikustudio::system_settings_ui {
namespace {
enum Page { General, Viewport, Rendering, Keyboard, Backup, PageCount };
constexpr int navId = 601, headerTitleId = 602, scrollHostId = 607,
    firstButton = 620, catalogList = 60012;
constexpr UINT guideOpacity = 60001, keysEdit = 60002, keysImport = 60003,
    keysExport = 60004, settingsImport = 60005, settingsExport = 60006, legIkPole = 60007,
    silhouetteHull = 60009, multiKeyBatchDrag = 60010, modelComboViewportPick = 60011,
    videoExportFrameProgress = 60013, shortcutViewportPickBone = 60014,
    langPacksReload = 60015, langTemplateExport = 60016,
    guideVisible = 60017, saveDefaultScenePreset = 60018, clearDefaultScenePreset = 60019;

struct Caption { const wchar_t* zh; const wchar_t* en; const wchar_t* ja; };
const wchar_t* Local(MMDApp* app, Caption text) {
    return app->EnglishUI() == 2 ? text.zh : app->EnglishUI() ? text.en : text.ja;
}
std::wstring LocalizedText(MMDApp* app, const char* scopeId, const char* enKey, Caption fallback) {
    if (enKey && enKey[0]) {
        try {
            auto& loc = plugins::GlobalLocalizationService();
            const std::string lang = loc.CurrentLanguage();
            if (lang != "en" && lang != "ja" && lang != "zh-CN") {
                std::string hit;
                if (loc.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, scopeId,
                                           MMS_I18N_KIND_STATIC_UI, enKey, hit)) {
                    return plugins::Wide(hit);
                }
            }
        } catch (...) {}
    }
    return Local(app, fallback);
}
std::wstring TranslateRowLabel(const std::wstring& text) {
    if (text.empty()) return text;
    try {
        auto& loc = plugins::GlobalLocalizationService();
        const std::string lang = loc.CurrentLanguage();
        if (lang == "en" || lang == "ja" || lang == "zh-CN") return text;
        std::string hit;
        if (loc.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.dialog.settings",
                                   MMS_I18N_KIND_STATIC_UI, plugins::Utf8(text), hit)) {
            return plugins::Wide(hit);
        }
    } catch (...) {}
    return text;
}
LONG DluX(HWND dlg, LONG dlu) {
    RECT r{0, 0, dlu, 0};
    MapDialogRect(dlg, &r);
    return r.right;
}
LONG DluY(HWND dlg, LONG dlu) {
    RECT r{0, 0, 0, dlu};
    MapDialogRect(dlg, &r);
    return r.bottom;
}
LONG MeasureTextPxWidth(HWND hwnd, HFONT font, const std::wstring& text) {
    if (text.empty()) return 0;
    HDC hdc = GetDC(hwnd);
    if (!hdc) return 0;
    HGDIOBJ prev = font ? SelectObject(hdc, font) : nullptr;
    SIZE sz{};
    const BOOL ok = GetTextExtentPoint32W(hdc, text.c_str(), static_cast<int>(text.size()), &sz);
    if (font && prev) SelectObject(hdc, prev);
    ReleaseDC(hwnd, hdc);
    return (ok && sz.cx > 0) ? sz.cx : 0;
}
LONG MeasureWrappedTextPxHeight(HWND hwnd, HFONT font, const std::wstring& text, LONG maxWidthPx) {
    if (text.empty() || maxWidthPx <= 0) return 0;
    HDC hdc = GetDC(hwnd);
    if (!hdc) return 0;
    HGDIOBJ prev = font ? SelectObject(hdc, font) : nullptr;
    RECT rc{0, 0, maxWidthPx, 0};
    DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &rc,
              DT_CALCRECT | DT_WORDBREAK | DT_LEFT | DT_NOPREFIX);
    if (font && prev) SelectObject(hdc, prev);
    ReleaseDC(hwnd, hdc);
    return rc.bottom - rc.top;
}
constexpr Caption pages[] = {
    {L"常规与界面", L"General & Interface", L"一般と表示"},
    {L"视口与编辑", L"Viewport & Editing", L"ビューと編集"},
    {L"渲染与设备", L"Rendering & Devices", L"描画とデバイス"},
    {L"快捷键", L"Keyboard Shortcuts", L"ショートカット"},
    {L"备份与配置", L"Backup & Config", L"バックアップと設定"}
};
constexpr Caption title{L"设置", L"Settings", L"設定"};

// Remember the last active settings page across close/reopen in this session.
int lastCenterPage = General;

void RefreshPreviewWindow(MMDApp* app) {
    if (!app) return;
    if (HWND main = app->MainWindow()) InvalidateRect(main, &app->ViewportRect(), FALSE);
    if (HWND floating = app->FloatingWindow()) InvalidateRect(floating, nullptr, FALSE);
    PresentViewportPreview(app);
}

// Grouped sections rendered as BS_GROUPBOX cards on the right detail pane.
// Empty sections are omitted automatically; Keyboard uses its own catalog +
// horizontal action bar layout.
struct SectionNames { Caption names[3]; int count; };
constexpr SectionNames sections[PageCount] = {
    {{{L"语言与翻译", L"Language & translation", L"言語と翻訳"},
      {L"窗口与显示", L"Window & display", L"ウィンドウと表示"}}, 2},
    {{{L"视口辅助", L"Viewport guides", L"ビュー補助"},
      {L"骨骼与姿态编辑", L"Bone & pose editing", L"ボーンとポーズ編集"},
      {L"导出与进度", L"Export & progress", L"出力と進捗"}}, 3},
    {{{L"图形设备", L"Graphics device", L"描画デバイス"},
      {L"模型外观", L"Model appearance", L"モデル外観"}}, 2},
    {{}, 0},
    {{{L"历史、备份与缓存", L"History, backup & cache", L"履歴・バックアップ・キャッシュ"},
      {L"全部设置迁移", L"Settings transfer", L"設定ファイルの移行"},
      {L"默认空白工程预设", L"Default blank scene preset", L"新規・起動時の既定シーン"}}, 3},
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
    // Optional plugin actions, including MMSNvidiaAAFix, stay in Help.
    // Help keeps the language shortcut alongside the direct picker in General.
    switch (id) {
    case 260: case 310: case 311: case 281: case 301: case 32817: return General;
    case 32810: case 32819: case 32820: return Viewport;
    case kCommand: case 32813: case cache_manager_ui::kCommand: return Backup;
    default: return -1;
    }
}
int SectionOf(UINT id) {
    switch (id) {
    case 260: case 310: case 311: case langPacksReload: case langTemplateExport: return 0; // General: language & translation
    case 32817: case 281: case 301: return 1;           // General: window & display
    case 32810: case guideOpacity: case guideVisible: return 0; // Viewport: guides
    case 32819: case 32820: case legIkPole: case multiKeyBatchDrag:
    case modelComboViewportPick: case shortcutViewportPickBone: return 1;   // Viewport: bone & pose editing
    case videoExportFrameProgress: return 2; // Viewport: export & progress
    case silhouetteHull: return 1;    // Rendering: model appearance
    case kCommand: case 32813: case cache_manager_ui::kCommand: return 0; // Backup: history, backup & cache
    case settingsImport: case settingsExport: return 1; // Backup: full settings transfer
    case saveDefaultScenePreset: case clearDefaultScenePreset: return 2; // Backup: default blank scene preset
    default: return 0;
    }
}
bool IsCheckboxCommand(UINT id) {
    switch (id) {
    case 311: case 281: case 301: case 32819: case 32820:
    case guideVisible:
    case legIkPole: case multiKeyBatchDrag:
    case modelComboViewportPick: case shortcutViewportPickBone: case videoExportFrameProgress:
    case silhouetteHull: return true;
    default: return false;
    }
}
// Commands that toggle or cycle state without opening a MainWindow-owned modal
// dialog can be dispatched directly and refreshed in-place with zero flicker.
bool IsInPlaceCommand(UINT id) {
    switch (id) {
    case 310: case 311: case 281: case 301:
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
    std::vector<std::string> languageCodes;
    HWND scrollHost = nullptr;
    HWND catalog = nullptr;
    HFONT titleFont = nullptr;
    HFONT customBodyFont = nullptr;
    int scrollY = 0;
    int contentHeightPx = 0;
    int lineStepPx = 24;
    int wheelRemainder = 0;
    int catalogWheelRemainder = 0;
    bool hasVScroll = false;
};
HWND DynamicCtrl(const CenterState& state, int id) {
    return state.scrollHost ? GetDlgItem(state.scrollHost, id) : nullptr;
}
void ApplyScrollDelta(CenterState& state, int newScrollY) {
    if (!state.scrollHost || !IsWindow(state.scrollHost)) return;
    RECT rc{};
    GetClientRect(state.scrollHost, &rc);
    const int pagePx = (std::max)(0, static_cast<int>(rc.bottom - rc.top));
    const int maxScroll = (std::max)(0, state.contentHeightPx - pagePx);
    const int clamped = std::clamp(newScrollY, 0, maxScroll);
    const int delta = state.scrollY - clamped;
    state.scrollY = clamped;
    SCROLLINFO si{sizeof(si)};
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = maxScroll > 0 ? (std::max)(0, state.contentHeightPx - 1) : 0;
    si.nPage = static_cast<UINT>(maxScroll > 0 ? pagePx : 0);
    si.nPos = state.scrollY;
    SetScrollInfo(state.scrollHost, SB_VERT, &si, TRUE);
    if (delta != 0) {
        ScrollWindowEx(state.scrollHost, 0, delta, nullptr, nullptr, nullptr, nullptr,
                       SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
        UpdateWindow(state.scrollHost);
    }
}
void UpdateScrollBar(CenterState& state, int contentHeightPx) {
    state.contentHeightPx = (std::max)(0, contentHeightPx);
    if (!state.scrollHost || !IsWindow(state.scrollHost)) return;
    RECT rc{};
    GetClientRect(state.scrollHost, &rc);
    const int pagePx = (std::max)(0, static_cast<int>(rc.bottom - rc.top));
    const bool needScroll = state.contentHeightPx > pagePx;
    if (needScroll != state.hasVScroll) {
        state.hasVScroll = needScroll;
        ShowScrollBar(state.scrollHost, SB_VERT, needScroll ? TRUE : FALSE);
    }
    const int maxScroll = needScroll ? (std::max)(0, state.contentHeightPx - pagePx) : 0;
    state.scrollY = std::clamp(state.scrollY, 0, maxScroll);
    SCROLLINFO si{sizeof(si)};
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = needScroll ? (std::max)(0, state.contentHeightPx - 1) : 0;
    si.nPage = static_cast<UINT>(needScroll ? pagePx : 0);
    si.nPos = state.scrollY;
    SetScrollInfo(state.scrollHost, SB_VERT, &si, TRUE);
}
LRESULT CALLBACK ScrollHostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<CenterState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_ERASEBKGND) {
        HDC hdc = reinterpret_cast<HDC>(wp);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH brush = reinterpret_cast<HBRUSH>(SendMessageW(GetParent(hwnd), WM_CTLCOLORDLG, wp, reinterpret_cast<LPARAM>(GetParent(hwnd))));
        FillRect(hdc, &rc, brush ? brush : GetSysColorBrush(COLOR_3DFACE));
        return 1;
    }
    if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN || msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) {
        return SendMessageW(GetParent(hwnd), msg, wp, lp);
    }
    if (msg == WM_COMMAND || msg == WM_NOTIFY) {
        return SendMessageW(GetParent(hwnd), msg, wp, lp);
    }
    if (msg == WM_VSCROLL && state && state->hasVScroll) {
        SCROLLINFO si{sizeof(si)};
        si.fMask = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &si);
        int target = state->scrollY;
        const int lineStep = (std::max)(12, state->lineStepPx);
        const int pageStep = (std::max)(lineStep, static_cast<int>(si.nPage) - lineStep);
        switch (LOWORD(wp)) {
        case SB_LINEUP: target -= lineStep; break;
        case SB_LINEDOWN: target += lineStep; break;
        case SB_PAGEUP: target -= pageStep; break;
        case SB_PAGEDOWN: target += pageStep; break;
        case SB_TOP: target = 0; break;
        case SB_BOTTOM: target = state->contentHeightPx; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: target = si.nTrackPos; break;
        default: return 0;
        }
        ApplyScrollDelta(*state, target);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL && state && state->hasVScroll) {
        const short wheelDelta = GET_WHEEL_DELTA_WPARAM(wp);
        if (wheelDelta == 0) return 0;
        UINT lines = 3;
        if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
        if (lines == 0) return 0;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int pagePx = (std::max)(12, static_cast<int>(rc.bottom - rc.top));
        const int lineStep = (std::max)(12, state->lineStepPx);
        const int step = lines == WHEEL_PAGESCROLL
            ? (std::max)(lineStep, pagePx - lineStep)
            : lineStep * static_cast<int>(lines);
        // Accumulate high-precision wheel / touchpad deltas so small ticks are never dropped.
        const int total = state->wheelRemainder - static_cast<int>(wheelDelta) * step;
        const int offset = total / WHEEL_DELTA;
        state->wheelRemainder = total % WHEEL_DELTA;
        if (offset != 0) ApplyScrollDelta(*state, state->scrollY + offset);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
void EnsureScrollHostClass() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ScrollHostProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = GetSysColorBrush(COLOR_3DFACE);
    wc.lpszClassName = L"MMS_SettingsScrollHost";
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) registered = true;
}
HFONT ActiveDialogFont(HWND dlg, const CenterState& state) {
    return state.customBodyFont ? state.customBodyFont
                                : reinterpret_cast<HFONT>(SendMessageW(dlg, WM_GETFONT, 0, 0));
}
void RefreshCustomFont(HWND dlg, CenterState& state) {
    if (state.customBodyFont) {
        DeleteObject(state.customBodyFont);
        state.customBodyFont = nullptr;
    }
    try {
        auto& loc = plugins::GlobalLocalizationService();
        const std::string lang = loc.CurrentLanguage();
        if (lang == "en" || lang == "ja" || lang == "zh-CN") return;
        const std::string family = loc.CurrentFontFamily();
        if (family.empty()) return;
        const std::wstring wide = plugins::Wide(family);
        if (wide.size() >= LF_FACESIZE) return;
        if (HFONT base = reinterpret_cast<HFONT>(SendMessageW(dlg, WM_GETFONT, 0, 0))) {
            LOGFONTW lf{};
            if (GetObjectW(base, sizeof(lf), &lf)) {
                wcscpy_s(lf.lfFaceName, wide.c_str());
                state.customBodyFont = CreateFontIndirectW(&lf);
            }
        }
    } catch (...) {}
}
void AddRow(std::vector<Row>& rows, MMDApp* app, UINT id, Caption caption, int section) {
    rows.push_back({id, nullptr, 0, Local(app, caption), section});
}
HWND CreateChildPx(HWND parent, HWND fontOwner, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
    LONG x, LONG y, LONG w, LONG h) {
    HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
        x, y, w, h,
        parent, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    if (child) SendMessageW(child, WM_SETFONT, SendMessageW(fontOwner, WM_GETFONT, 0, 0), FALSE);
    return child;
}
void RefreshChrome(HWND dlg, CenterState& state) {
    RefreshCustomFont(dlg, state);
    SetWindowTextW(dlg, LocalizedText(state.app, "mms.dialog.settings", "Settings", title).c_str());
    SetDlgItemTextW(dlg, IDCANCEL, LocalizedText(state.app, "mms.core", "Close", {L"关闭", L"Close", L"閉じる"}).c_str());
    HWND nav = GetDlgItem(dlg, navId);
    SendMessageW(nav, WM_SETFONT, reinterpret_cast<WPARAM>(ActiveDialogFont(dlg, state)), FALSE);
    SendMessageW(nav, LB_RESETCONTENT, 0, 0);
    for (const auto page : pages)
        SendMessageW(nav, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Local(state.app, page)));
    SendMessageW(nav, LB_SETCURSEL, state.page, 0);
}
// The keyboard page lists the complete map: the rebindable actions first and
// then the shortcuts the legacy input pump consumes, so the page never looks
// like it only covers a handful of commands.
// Forward wheel input from the left navigation ListBox to the dialog when the
// pointer is hovering over the right-hand settings page or shortcut catalog.
LRESULT CALLBACK NavWheelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                              UINT_PTR id, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, NavWheelProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_MOUSEWHEEL) {
        const POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        RECT navRc{};
        if (GetWindowRect(hwnd, &navRc) && !PtInRect(&navRc, pt)) {
            if (HWND parent = GetParent(hwnd))
                return SendMessageW(parent, WM_MOUSEWHEEL, wp, lp);
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
// Bypass Windows' slow ListBox smooth-scroll animation so wheel scrolling in
// the shortcut catalog tracks finger movement immediately without lag.
LRESULT CALLBACK CatalogWheelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR refData) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, CatalogWheelProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_MOUSEWHEEL) {
        auto* state = reinterpret_cast<CenterState*>(refData);
        const short wheelDelta = GET_WHEEL_DELTA_WPARAM(wp);
        if (!state || wheelDelta == 0) return 0;
        UINT lines = 3;
        if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
        if (lines == 0) return 0;
        const int count = static_cast<int>(SendMessageW(hwnd, LB_GETCOUNT, 0, 0));
        if (count <= 0) return 0;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int itemH = (std::max)(1, static_cast<int>(SendMessageW(hwnd, LB_GETITEMHEIGHT, 0, 0)));
        const int visibleRows = (std::max)(1, static_cast<int>(rc.bottom - rc.top) / itemH);
        const int maxTop = (std::max)(0, count - visibleRows);
        const int stepLines = lines == WHEEL_PAGESCROLL
            ? (std::max)(1, visibleRows - 1)
            : static_cast<int>(lines);
        const int total = state->catalogWheelRemainder - static_cast<int>(wheelDelta) * stepLines;
        const int deltaRows = total / WHEEL_DELTA;
        state->catalogWheelRemainder = total % WHEEL_DELTA;
        if (deltaRows != 0) {
            const int curTop = static_cast<int>(SendMessageW(hwnd, LB_GETTOPINDEX, 0, 0));
            const int nextTop = std::clamp(curTop + deltaRows, 0, maxTop);
            if (nextTop != curTop) {
                SendMessageW(hwnd, LB_SETTOPINDEX, static_cast<WPARAM>(nextTop), 0);
                UpdateWindow(hwnd);
            }
        }
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
void FillShortcutCatalog(HWND dlg, CenterState& state, LONG w, LONG h) {
    const LONG btnH = DluY(dlg, 17);
    const LONG gapY = DluY(dlg, 6);
    const LONG listH = (std::max)(DluY(dlg, 40), h - btnH - gapY);
    state.catalog = CreateChildPx(state.scrollHost, dlg, L"LISTBOX", L"",
        WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | WS_BORDER | LBS_NOINTEGRALHEIGHT,
        catalogList, 0, 0, w, listH);
    if (!state.catalog) return;
    state.catalogWheelRemainder = 0;
    SetWindowSubclass(state.catalog, CatalogWheelProc, 1, reinterpret_cast<DWORD_PTR>(&state));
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
void RefreshPage(HWND dlg, CenterState& state, bool resetScroll = false) {
    for (HWND child : state.dynamicControls)
        if (IsWindow(child)) DestroyWindow(child);
    state.dynamicControls.clear();
    state.visibleRows.clear();
    state.languageCodes.clear();
    state.catalog = nullptr;
    state.page = std::clamp(state.page, 0, PageCount - 1);
    SetDlgItemTextW(dlg, headerTitleId, Local(state.app, pages[state.page]));
    if (!state.scrollHost || !IsWindow(state.scrollHost)) return;
    state.lineStepPx = (std::max)(16, static_cast<int>(DluY(dlg, 14)));
    if (resetScroll) {
        state.scrollY = 0;
        state.wheelRemainder = 0;
        state.catalogWheelRemainder = 0;
    }

    std::vector<Row> allRows;
    if (state.page == Backup) cache_manager_ui::RefreshMenu(state.app);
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
    if (state.page == General) {
        AddRow(allRows, state.app, langPacksReload,
            {L"语言包 / 重载…", L"Language Packs / Reload…", L"言語パック / 再読込…"}, 0);
        AddRow(allRows, state.app, langTemplateExport,
            {L"导出语言模板…", L"Export Language Template…", L"言語テンプレート出力…"}, 0);
    }
    if (state.page == Viewport) {
        AddRow(allRows, state.app, guideVisible,
            {L"显示操作轴辅助线", L"Show axis guides", L"軸ガイドを表示"}, 0);
        if (viewport_corner_settings::GuideVisible())
            allRows.back().flags |= MFS_CHECKED;
        AddRow(allRows, state.app, guideOpacity,
            {L"操作轴辅助线外观（不透明度与分轴配色）…",
             L"Axis guide opacity and colors…",
             L"軸ガイドの不透明度と色…"}, 0);
        AddRow(allRows, state.app, legIkPole, {L"用 FK 旋转控制 IK 极向量", L"Control IK pole vectors with FK rotation",
            L"FK 回転で IK ポールベクトルを制御する"}, 1);
        AddRow(allRows, state.app, multiKeyBatchDrag, {L"多选帧时将操作视为批量偏移", L"Treat edits as batch offsets when multiple keys are selected",
            L"複数選択時は操作を一括オフセットとして扱う"}, 1);
        if (viewport_corner_settings::MultiKeyBatchDragEnabled())
            allRows.back().flags |= MFS_CHECKED;
        AddRow(allRows, state.app, modelComboViewportPick, {L"模型下拉框插入 [视口吸取] 入口",
            L"Insert [Viewport Pick] in model dropdowns",
            L"モデル選択に [ビューポート吸取] を表示"}, 1);
        if (viewport_corner_settings::ModelComboViewportPickEnabled())
            allRows.back().flags |= MFS_CHECKED;
        AddRow(allRows, state.app, shortcutViewportPickBone,
            {L"模型视图吸取骨骼（关闭时吸取并切换物体）",
             L"Model mode viewport pick selects bone (off: pick and switch model)",
             L"モデル操作時のビューポート吸取でボーンを選択（オフ時はモデルを切替）"}, 1);
        if (viewport_corner_settings::ShortcutViewportPickBoneEnabled())
            allRows.back().flags |= MFS_CHECKED;
        AddRow(allRows, state.app, videoExportFrameProgress, {L"视频导出显示单帧进度条",
            L"Show single-frame progress bar during video export",
            L"動画出力で単フレーム進捗バーを表示"}, 2);
        if (viewport_corner_settings::VideoExportFrameProgressEnabled())
            allRows.back().flags |= MFS_CHECKED;
    }
    if (state.page == Rendering) {
        antialias::Initialize(state.app);
        AddRow(allRows, state.app, silhouetteHull, {L"壳状轮廓线 (Silhouette Hull)", L"Silhouette Hull Outline", L"シルエットハル輪郭線"}, 1);
        if (state.app->antialiasing.silhouetteHullEnabled)
            allRows.back().flags |= MFS_CHECKED;
    }
    if (state.page == Keyboard) {
        AddRow(allRows, state.app, keysEdit, {L"设置快捷键…", L"Configure shortcuts…", L"ショートカットを設定…"}, 0);
        AddRow(allRows, state.app, keysImport, {L"导入快捷键配置…", L"Import shortcuts…", L"ショートカットを読み込む…"}, 0);
        AddRow(allRows, state.app, keysExport, {L"导出快捷键配置…", L"Export shortcuts…", L"ショートカットを書き出す…"}, 0);
    }
    if (state.page == Backup) {
        AddRow(allRows, state.app, settingsImport, {L"导入所有设置…", L"Import all settings…", L"すべての設定を読み込む…"}, 1);
        AddRow(allRows, state.app, settingsExport, {L"导出所有设置…", L"Export all settings…", L"すべての設定を書き出す…"}, 1);
        AddRow(allRows, state.app, saveDefaultScenePreset,
            {L"保存当前空白工程为默认预设",
             L"Save current blank scene as default preset",
             L"現在の空シーンを既定プリセットとして保存"}, 2);
        AddRow(allRows, state.app, clearDefaultScenePreset,
            {L"恢复默认空白工程预设",
             L"Reset default blank scene preset",
             L"既定の空シーンプリセットを解除"}, 2);
        if (!default_scene_preset::HasPreset())
            allRows.back().flags |= MFS_DISABLED;
    }

    RECT hostRect{};
    GetClientRect(state.scrollHost, &hostRect);
    const LONG hostW = (std::max)(LONG(1), hostRect.right - hostRect.left);
    const LONG hostH = (std::max)(LONG(1), hostRect.bottom - hostRect.top);
    if (state.page == Keyboard) {
        state.scrollY = 0;
        UpdateScrollBar(state, 0);
        GetClientRect(state.scrollHost, &hostRect);
        const LONG kbW = (std::max)(LONG(1), hostRect.right - hostRect.left);
        const LONG kbH = (std::max)(LONG(1), hostRect.bottom - hostRect.top);
        FillShortcutCatalog(dlg, state, kbW, kbH);
        const size_t count = allRows.size();
        const LONG gap = DluX(dlg, 7);
        const LONG btnH = DluY(dlg, 17);
        const LONG btnY = (std::max)(LONG(0), kbH - btnH);
        const LONG buttonWidth = count ? (kbW - gap * static_cast<LONG>(count - 1)) / static_cast<LONG>(count) : 0;
        for (size_t i = 0; i < count; ++i) {
            const LONG left = static_cast<LONG>(i) * (buttonWidth + gap);
            const LONG right = (i + 1 == count) ? kbW : (left + buttonWidth);
            HWND button = CreateChildPx(state.scrollHost, dlg, L"BUTTON", allRows[i].text.c_str(),
                WS_TABSTOP | BS_PUSHBUTTON, firstButton + static_cast<int>(i), left, btnY, right - left, btnH);
            if (button) {
                EnableWindow(button, !(allRows[i].flags & MFS_DISABLED));
                state.dynamicControls.push_back(button);
            }
            state.visibleRows.push_back(allRows[i]);
        }
        return;
    }

    HFONT bodyFont = ActiveDialogFont(dlg, state);
    const LONG padX = DluX(dlg, 8);
    const LONG rowGap = DluY(dlg, 3);
    const LONG groupTopPad = DluY(dlg, 13);
    const LONG groupBottomPad = DluY(dlg, 7);
    const LONG groupGap = DluY(dlg, 6);
    const LONG bottomMargin = DluY(dlg, 2);
    const LONG minCheckH = DluY(dlg, 13);
    const LONG minBtnH = DluY(dlg, 16);
    const LONG checkBoxIndentPx = DluX(dlg, 14) + 4;
    const LONG btnPadXPx = DluX(dlg, 10) + 4;
    const LONG textPadYPx = (std::max)(LONG(4), DluY(dlg, 3));
    state.lineStepPx = (std::max)(16, static_cast<int>(minCheckH + rowGap));

    const int sectionCount = sections[state.page].count;
    struct PreparedGroup {
        int section = 0;
        std::vector<const Row*> rows;
        std::vector<std::wstring> labels;
        std::vector<LONG> heights;
        LONG totalGroupHeight = 0;
    };
    const auto buildGroups = [&](LONG availGroupW, LONG& outTotalHeight) {
        std::vector<PreparedGroup> groups;
        const LONG innerW = (std::max)(LONG(40), availGroupW - padX * 2);
        LONG cursor = 0;
        for (int sec = 0; sec < sectionCount; ++sec) {
            PreparedGroup g;
            g.section = sec;
            for (const Row& row : allRows) {
                if (row.section != sec) continue;
                std::wstring label = TranslateRowLabel(row.text);
                LONG rowH = minBtnH;
                if (row.command == 260) {
                    rowH = minBtnH;
                } else if (IsCheckboxCommand(row.command)) {
                    const LONG textW = (std::max)(LONG(20), innerW - checkBoxIndentPx);
                    const LONG measuredH = MeasureWrappedTextPxHeight(state.scrollHost, bodyFont, label, textW);
                    rowH = (std::max)(minCheckH, measuredH + textPadYPx);
                } else {
                    const LONG textW = (std::max)(LONG(20), innerW - btnPadXPx);
                    const LONG measuredH = MeasureWrappedTextPxHeight(state.scrollHost, bodyFont, label, textW);
                    rowH = (std::max)(minBtnH, measuredH + textPadYPx);
                }
                g.rows.push_back(&row);
                g.labels.push_back(std::move(label));
                g.heights.push_back(rowH);
            }
            if (g.rows.empty()) continue;
            LONG contentH = 0;
            for (size_t i = 0; i < g.rows.size(); ++i) {
                contentH += g.heights[i];
                if (i + 1 < g.rows.size()) contentH += rowGap;
            }
            g.totalGroupHeight = groupTopPad + contentH + groupBottomPad;
            cursor += g.totalGroupHeight + groupGap;
            groups.push_back(std::move(g));
        }
        outTotalHeight = groups.empty() ? 0 : (cursor - groupGap + bottomMargin);
        return groups;
    };

    // Determine scrollbar visibility first so right margin never sits under the scrollbar.
    LONG availW = hostW;
    LONG totalContentH = 0;
    auto groups = buildGroups(availW, totalContentH);
    const bool needScroll = totalContentH > hostH;
    if (needScroll != state.hasVScroll) {
        state.hasVScroll = needScroll;
        ShowScrollBar(state.scrollHost, SB_VERT, needScroll ? TRUE : FALSE);
        GetClientRect(state.scrollHost, &hostRect);
        availW = (std::max)(LONG(1), hostRect.right - hostRect.left);
        groups = buildGroups(availW, totalContentH);
    }
    UpdateScrollBar(state, static_cast<int>(totalContentH));
    GetClientRect(state.scrollHost, &hostRect);
    availW = (std::max)(LONG(1), hostRect.right - hostRect.left);
    const LONG innerW = (std::max)(LONG(40), availW - padX * 2);

    LONG cursorY = -state.scrollY;
    for (const auto& g : groups) {
        HWND group = CreateChildPx(state.scrollHost, dlg, L"BUTTON",
            Local(state.app, sections[state.page].names[g.section]),
            BS_GROUPBOX, -1, 0, cursorY, availW, g.totalGroupHeight);
        if (group) {
            if (state.customBodyFont) SendMessageW(group, WM_SETFONT, reinterpret_cast<WPARAM>(state.customBodyFont), FALSE);
            state.dynamicControls.push_back(group);
        }

        LONG rowY = cursorY + groupTopPad;
        for (size_t i = 0; i < g.rows.size(); ++i) {
            const Row* row = g.rows[i];
            const bool check = IsCheckboxCommand(row->command);
            const LONG rowH = g.heights[i];
            const int ctrlId = firstButton + static_cast<int>(state.visibleRows.size());
            if (row->command == 260) {
                const std::wstring langText = LocalizedText(
                    state.app, "mms.dialog.settings", "Interface language",
                    {L"界面语言", L"Interface language", L"表示言語"});
                const LONG measured = MeasureTextPxWidth(state.scrollHost, bodyFont, langText) + DluX(dlg, 6);
                const LONG labelW = std::clamp<LONG>(measured, DluX(dlg, 60), (std::max)(DluX(dlg, 60), innerW / 2));
                HWND label = CreateChildPx(state.scrollHost, dlg, L"STATIC", langText.c_str(),
                    SS_LEFT | SS_CENTERIMAGE, -1, padX, rowY, labelW, rowH);
                if (label) {
                    if (state.customBodyFont) SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(state.customBodyFont), FALSE);
                    state.dynamicControls.push_back(label);
                }
                const LONG comboX = padX + labelW + DluX(dlg, 4);
                const LONG comboW = (std::max)(DluX(dlg, 40), availW - padX - comboX);
                HWND combo = CreateChildPx(state.scrollHost, dlg, L"COMBOBOX", L"",
                    WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                    ctrlId, comboX, rowY + 1, comboW, DluY(dlg, 90));
                if (combo) {
                    if (state.customBodyFont) SendMessageW(combo, WM_SETFONT, reinterpret_cast<WPARAM>(state.customBodyFont), FALSE);
                    auto& languages = plugins::GlobalLocalizationService();
                    const auto current = languages.CurrentLanguage();
                    for (const auto& choice : languages.LanguageChoices()) {
                        std::wstring name;
                        try { name = plugins::Wide(choice.displayName); }
                        catch (const std::invalid_argument&) { continue; }
                        const auto index = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
                        if (index < 0) continue;
                        // Keep the code even if a plugin unregisters or reorders languages while open.
                        state.languageCodes.push_back(choice.code);
                        if (choice.code == current) SendMessageW(combo, CB_SETCURSEL, index, 0);
                    }
                    EnableWindow(combo, !(row->flags & MFS_DISABLED));
                    state.dynamicControls.push_back(combo);
                }
            } else {
                const bool multiline = rowH > (check ? minCheckH + 2 : minBtnH + 2);
                DWORD style = WS_TABSTOP | (check ? BS_AUTOCHECKBOX : BS_PUSHBUTTON);
                if (multiline) style |= BS_MULTILINE;
                HWND control = CreateChildPx(state.scrollHost, dlg, L"BUTTON", g.labels[i].c_str(),
                    style, ctrlId, padX, rowY, innerW, rowH);
                if (control) {
                    if (state.customBodyFont) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(state.customBodyFont), FALSE);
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
            rowY += rowH + rowGap;
        }
        cursorY += g.totalGroupHeight + groupGap;
    }
    RedrawWindow(state.scrollHost, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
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
            state->scrollY = 0;
            state->contentHeightPx = 0;
            state->hasVScroll = false;
            state->page = std::clamp(state->page, 0, PageCount - 1);
            EnsureScrollHostClass();
            RECT hostRc{122, 28, 460, 258};
            MapDialogRect(dlg, &hostRc);
            state->scrollHost = CreateWindowExW(
                WS_EX_CONTROLPARENT, L"MMS_SettingsScrollHost", L"",
                WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_VSCROLL,
                hostRc.left, hostRc.top, hostRc.right - hostRc.left, hostRc.bottom - hostRc.top,
                dlg, reinterpret_cast<HMENU>(INT_PTR(scrollHostId)), GetModuleHandleW(nullptr), state);
            if (state->scrollHost) ShowScrollBar(state->scrollHost, SB_VERT, FALSE);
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
            if (HWND nav = GetDlgItem(dlg, navId))
                SetWindowSubclass(nav, NavWheelProc, 1, 0);
            RefreshChrome(dlg, *state);
            RefreshPage(dlg, *state);
            return TRUE;
        }
        if (msg == WM_DESTROY) {
            if (state && state->titleFont) {
                DeleteObject(state->titleFont);
                state->titleFont = nullptr;
            }
            if (state && state->customBodyFont) {
                DeleteObject(state->customBodyFont);
                state->customBodyFont = nullptr;
            }
            if (state) state->scrollHost = nullptr;
            return FALSE;
        }
        if (msg == WM_MOUSEWHEEL && state) {
            const POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (state->catalog && IsWindow(state->catalog)) {
                RECT catRc{};
                if (GetWindowRect(state->catalog, &catRc) && PtInRect(&catRc, pt))
                    return SendMessageW(state->catalog, WM_MOUSEWHEEL, wp, lp);
            }
            if (state->scrollHost && state->hasVScroll) {
                RECT hostRc{};
                if (GetWindowRect(state->scrollHost, &hostRc) && PtInRect(&hostRc, pt))
                    return SendMessageW(state->scrollHost, WM_MOUSEWHEEL, wp, lp);
            }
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
                RefreshPage(dlg, *state, true);
            }
            return TRUE;
        }
        if (id < firstButton || id - firstButton >= static_cast<int>(state->visibleRows.size())) return FALSE;
        const Row row = state->visibleRows[id - firstButton];
        HWND rowCtrl = DynamicCtrl(*state, id);
        if (row.command == 260) {
            if (HIWORD(wp) != CBN_SELCHANGE) return FALSE;
            const LRESULT sel = rowCtrl ? SendMessageW(rowCtrl, CB_GETCURSEL, 0, 0) : CB_ERR;
            if (sel >= 0 && static_cast<size_t>(sel) < state->languageCodes.size()) {
                const auto code = state->languageCodes[sel];
                SwitchUiLanguage(state->app, code);
                RefreshChrome(dlg, *state);
                RefreshPage(dlg, *state);
            }
            return TRUE;
        }
        if (HIWORD(wp) != BN_CLICKED) return FALSE;
        if (row.submenu) {
            RECT rect{};
            if (rowCtrl) GetWindowRect(rowCtrl, &rect);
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
            const bool checked = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!viewport_corner_settings::SetLegIkPoleEnabled(checked)) {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, viewport_corner_settings::LegIkPoleEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"未能保存IK 极向量设置。", L"Could not save the IK pole setting.",
                    L"IK ポールの設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            } else {
                RefreshPreviewWindow(state->app);
            }
        } else if (row.command == multiKeyBatchDrag) {
            const bool checked = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!viewport_corner_settings::SetMultiKeyBatchDragEnabled(checked)) {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, viewport_corner_settings::MultiKeyBatchDragEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"未能保存多选帧联动拖动设置。", L"Could not save the multi-keyframe batch drag setting.",
                    L"複数選択キーの一括ドラッグ設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            }
        } else if (row.command == modelComboViewportPick) {
            const bool checked = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!viewport_corner_settings::SetModelComboViewportPickEnabled(checked)) {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, viewport_corner_settings::ModelComboViewportPickEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"未能保存模型下拉框视口吸取入口设置。",
                    L"Could not save the model dropdown viewport pick setting.",
                    L"モデル選択のビューポート吸取設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            }
        } else if (row.command == shortcutViewportPickBone) {
            const bool checked = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!viewport_corner_settings::SetShortcutViewportPickBoneEnabled(checked)) {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, viewport_corner_settings::ShortcutViewportPickBoneEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"未能保存快捷键视口吸取模式设置。",
                    L"Could not save the shortcut viewport pick mode setting.",
                    L"ショートカットのビューポート吸取モード設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            }
        } else if (row.command == videoExportFrameProgress) {
            const bool checked = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!viewport_corner_settings::SetVideoExportFrameProgressEnabled(checked)) {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, viewport_corner_settings::VideoExportFrameProgressEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"未能保存视频导出单帧进度条设置。",
                    L"Could not save the video export single-frame progress setting.",
                    L"動画出力の単フレーム進捗バー設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            }
        } else if (row.command == guideVisible) {
            const bool checked = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!viewport_corner_settings::SetGuideVisible(checked)) {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, viewport_corner_settings::GuideVisible() ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"未能保存操作轴辅助线显示设置。",
                    L"Could not save axis guide visibility.",
                    L"軸ガイドの表示設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            } else {
                RefreshPreviewWindow(state->app);
            }
        } else if (row.command == guideOpacity) {
            viewport_corner_settings::ShowGuideOpacityDialog(state->app, dlg);
        } else if (row.command == silhouetteHull) {
            const bool enabled = rowCtrl && SendMessageW(rowCtrl, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (antialias::SetSilhouetteHull(state->app, enabled)) {
                RefreshPreviewWindow(state->app);
            } else {
                if (rowCtrl) SendMessageW(rowCtrl, BM_SETCHECK, state->app->antialiasing.silhouetteHullEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
                MessageBoxW(dlg, Local(state->app, {L"无法保存模型轮廓线设置。", L"Could not save the outline settings.",
                    L"輪郭線の設定を保存できませんでした。"}), Local(state->app, title), MB_OK | MB_ICONERROR);
            }
        } else if (row.command == langPacksReload || row.command == langTemplateExport) {
            wchar_t exeDir[MAX_PATH]{};
            const DWORD exeLen = GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
            if (exeLen == 0 || exeLen >= MAX_PATH) {
                MessageBoxW(dlg, Local(state->app, {
                    L"无法定位程序目录。",
                    L"Could not locate application directory.",
                    L"アプリケーションフォルダを特定できませんでした。"}),
                    Local(state->app, title), MB_OK | MB_ICONERROR);
                return TRUE;
            }
            std::wstring langDir(exeDir, exeLen);
            const auto slash = langDir.find_last_of(L"\\/");
            if (slash != std::wstring::npos) langDir.resize(slash + 1);
            langDir += L"languages";
            CreateDirectoryW(langDir.c_str(), nullptr);
            auto& loc = plugins::GlobalLocalizationService();
            if (row.command == langPacksReload) {
                const auto loaded = loc.LoadPacksFromDirectory(langDir);
                const auto current = loc.CurrentLanguage();
                RefreshChrome(dlg, *state);
                RefreshPage(dlg, *state);
                ShellExecuteW(dlg, L"open", langDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                std::wstring msg = Local(state->app, {
                    L"当前语言：", L"Current language: ", L"現在の言語: "});
                msg += std::wstring(current.begin(), current.end());
                msg += Local(state->app, {
                    L"\n已加载规则表：", L"\nLoaded rule tables: ", L"\n読み込み済みルール表: "});
                msg += std::to_wstring(loaded);
                msg += Local(state->app, {
                    L"\n支持 .csv / .json 语言包，可直接添加新语言。",
                    L"\nSupports .csv / .json language packs; custom languages are added automatically.",
                    L"\n.csv / .json 言語パックに対応し、新規言語を自動追加します。"});
                MessageBoxW(dlg, msg.c_str(), Local(state->app, title), MB_OK | MB_ICONINFORMATION);
            } else {
                const std::wstring outFile = langDir + L"\\export_template.csv";
                if (loc.ExportCsvTemplate(outFile)) {
                    ShellExecuteW(dlg, L"open", langDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    std::wstring msg = Local(state->app, {
                        L"已导出语言模板：\n",
                        L"Exported language template:\n",
                        L"言語テンプレートを出力しました:\n"});
                    msg += outFile;
                    MessageBoxW(dlg, msg.c_str(), Local(state->app, title), MB_OK | MB_ICONINFORMATION);
                } else {
                    MessageBoxW(dlg, Local(state->app, {
                        L"导出语言模板失败，请检查目录写入权限。",
                        L"Failed to export language template. Check folder permissions.",
                        L"言語テンプレートの出力に失敗しました。フォルダの権限を確認してください。"}),
                        Local(state->app, title), MB_OK | MB_ICONERROR);
                }
            }
        } else if (row.command == settingsImport || row.command == settingsExport) {
            TransferAll(dlg, *state, row.command == settingsImport);
        } else if (row.command == saveDefaultScenePreset) {
            default_scene_preset::BlankCheck reason = default_scene_preset::BlankCheck::Ok;
            const auto result = default_scene_preset::SaveCurrentAsPreset(state->app, &reason);
            if (result == default_scene_preset::SaveResult::Ok) {
                MessageBoxW(dlg, Local(state->app, {
                    L"已保存当前空白工程为默认预设。\n下次启动或新建工程时将自动应用（含插件设置，不含模型、附件与非 0 关键帧）。",
                    L"Saved the current blank scene as the default preset.\nIt will be applied on startup and New project (includes plugin settings; excludes models, accessories, and non-zero keyframes).",
                    L"現在の空シーンを既定プリセットとして保存しました。\n次回起動時および新規作成時に自動適用されます（プラグイン設定を含み、モデル・アクセサリ・0 以外のキーフレームは含みません）。"}),
                    Local(state->app, title), MB_OK | MB_ICONINFORMATION);
                RefreshPage(dlg, *state);
            } else if (result == default_scene_preset::SaveResult::NotBlank) {
                Caption detail{
                    L"当前工程不是空白工程，无法保存为默认预设。\n请先移除所有模型、附件与非 0 关键帧后再试。",
                    L"The current scene is not blank and cannot be saved as the default preset.\nRemove all models, accessories, and non-zero keyframes first.",
                    L"現在のシーンは空ではないため、既定プリセットとして保存できません。\nモデル・アクセサリ・0 以外のキーフレームを先に削除してください。"};
                switch (reason) {
                case default_scene_preset::BlankCheck::HasModels:
                    detail = {
                        L"当前工程包含模型，无法保存为默认预设。\n请先移除所有模型后再保存（插件设置会被保留）。",
                        L"The current scene contains models and cannot be saved as the default preset.\nRemove all models first (plugin settings will be kept).",
                        L"現在のシーンにモデルが含まれているため保存できません。\n先にモデルを削除してください（プラグイン設定は保持されます）。"};
                    break;
                case default_scene_preset::BlankCheck::HasAccessories:
                    detail = {
                        L"当前工程包含附件，无法保存为默认预设。\n请先移除所有附件后再保存（插件设置会被保留）。",
                        L"The current scene contains accessories and cannot be saved as the default preset.\nRemove all accessories first (plugin settings will be kept).",
                        L"現在のシーンにアクセサリが含まれているため保存できません。\n先にアクセサリを削除してください（プラグイン設定は保持されます）。"};
                    break;
                case default_scene_preset::BlankCheck::HasNonZeroKeyframes:
                    detail = {
                        L"当前工程包含非 0 帧的关键帧，无法保存为默认预设。\n请先清除非 0 关键帧后再保存（第 0 帧默认设置与插件设置会被保留）。",
                        L"The current scene contains non-zero keyframes and cannot be saved as the default preset.\nRemove non-zero keyframes first (frame-0 defaults and plugin settings will be kept).",
                        L"現在のシーンに 0 以外のキーフレームが含まれているため保存できません。\n先に削除してください（0 フレーム目の設定とプラグイン設定は保持されます）。"};
                    break;
                case default_scene_preset::BlankCheck::HasMedia:
                    detail = {
                        L"当前工程包含音频文件，无法保存为默认预设。\n请先移除音频后再保存。",
                        L"The current scene contains audio media and cannot be saved as the default preset.\nRemove audio first.",
                        L"現在のシーンに音声が含まれているため保存できません。\n先に音声を削除してください。"};
                    break;
                default:
                    break;
                }
                MessageBoxW(dlg, Local(state->app, detail), Local(state->app, title), MB_OK | MB_ICONWARNING);
            } else {
                MessageBoxW(dlg, Local(state->app, {
                    L"保存默认空白工程预设失败，请检查数据目录写入权限。",
                    L"Failed to save the default blank scene preset. Check write permissions for the data folder.",
                    L"既定の空シーンプリセットの保存に失敗しました。データフォルダの書き込み権限を確認してください。"}),
                    Local(state->app, title), MB_OK | MB_ICONERROR);
            }
        } else if (row.command == clearDefaultScenePreset) {
            if (MessageBoxW(dlg, Local(state->app, {
                L"确定要清除已保存的默认空白工程预设，并恢复为内置默认值吗？",
                L"Clear the saved default blank scene preset and restore built-in defaults?",
                L"保存済みの既定空シーンプリセットを削除し、内蔵の既定値に戻しますか？"}),
                Local(state->app, title), MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES) {
                if (default_scene_preset::ClearPreset()) {
                    RefreshPage(dlg, *state);
                } else {
                    MessageBoxW(dlg, Local(state->app, {
                        L"无法清除默认空白工程预设，请检查文件权限。",
                        L"Could not clear the default blank scene preset. Check file permissions.",
                        L"既定の空シーンプリセットを削除できませんでした。権限を確認してください。"}),
                        Local(state->app, title), MB_OK | MB_ICONERROR);
                }
            }
        } else if (IsInPlaceCommand(row.command)) {
            SendMessageW(state->app->MainWindow(), WM_COMMAND, row.command, 0);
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
        state.scrollHost = nullptr;
        state.catalog = nullptr;
        state.titleFont = nullptr;
        state.customBodyFont = nullptr;
        state.scrollY = 0;
        state.contentHeightPx = 0;
        state.hasVScroll = false;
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
        const bool hideSetting = item.item.wID != 260 && Group(item.item.wID,item.item.hSubMenu) >= 0;
        if (!hideSetting && !(separator && !keepSeparator)) {
            keepSeparator = !separator;
            continue;
        }
        if (RemoveMenu(popup,i,MF_BYPOSITION)) parked.push_back(std::move(item));
    }
}
} // namespace mikumikustudio::system_settings_ui
