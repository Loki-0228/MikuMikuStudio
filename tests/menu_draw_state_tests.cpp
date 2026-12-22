#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <process.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <string>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "../src/window/viewport_corner_menu.hpp"

namespace {
using namespace mikumikustudio;
using viewport_corner_menu::kViewportCornerMenuCommand;
using viewport_tool_layout::Corner;
constexpr UINT cornerRow = 3;
constexpr UINT nextCommand = 302;

MMDApp* app = nullptr;
HMENU popup = nullptr;
HWND popupWindow = nullptr;
unsigned openings = 0, paints = 0, routedClicks = 0, unexpectedDraws = 0;
bool valid = true;

bool Check(bool value, const char* what) {
    if (!value) {
        std::fprintf(stderr, "FAIL opening=%u paint=%u: %s\n", openings, paints, what);
        valid = false;
    }
    return value;
}

void CheckLabel(Corner corner) {
    const int index = static_cast<int>(corner);
    const wchar_t* english[] = {L"Upper left", L"Upper right", L"Lower left", L"Lower right"};
    const wchar_t* positions[] = {L"左上", L"右上", L"左下", L"右下"};
    std::wstring expected;
    if (app->EnglishUI() == kUiChinese)
        expected = std::wstring(L"操作柄位置：") + positions[index];
    else if (app->EnglishUI() == kUiJapanese)
        expected = std::wstring(L"操作ハンドル位置：") + positions[index];
    else
        expected = std::wstring(L"Handle position: ") + english[index];
    wchar_t label[80]{};
    MENUITEMINFOW item{sizeof(item)};
    item.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STRING;
    item.dwTypeData = label;
    item.cch = 80;
    Check(GetMenuItemCount(popup) == 5 && GetMenuItemID(popup, 0) == 201 &&
          GetMenuItemID(popup, 1) == 301 && (GetMenuState(popup, 2, MF_BYPOSITION) & MF_SEPARATOR) &&
          GetMenuItemID(popup, 4) == nextCommand, "preserve Help items, separator and next row");
    Check(GetMenuItemInfoW(popup, cornerRow, TRUE, &item) &&
          item.wID == kViewportCornerMenuCommand && item.fType == MFT_STRING &&
          expected == label, "localized native corner item");
}

BOOL CALLBACK FindPopup(HWND window, LPARAM) {
    MENUBARINFO info{sizeof(info)};
    if (GetMenuBarInfo(window, OBJID_CLIENT, 0, &info) && info.hMenu == popup) {
        popupWindow = window;
        return FALSE;
    }
    return TRUE;
}

// Print the real native menu into a shared DC. Exercise all four ordinary
// combinations of checked and disabled while preserving the next text row.
void CheckPopupPaint(unsigned state) {
    RECT bounds{};
    if (!Check(GetWindowRect(popupWindow, &bounds) != FALSE, "popup rectangle")) return;
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!Check(dc && bitmap && pixels, "memory drawing fixture")) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return;
    }
    HGDIOBJ previous = SelectObject(dc, bitmap);
    HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    RECT all{0, 0, width, height};
    FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    IntersectClipRect(dc, 1, 1, width - 1, height - 1);
    RECT originalClip{}, actualClip{};
    GetClipBox(dc, &originalClip);
    constexpr COLORREF color = RGB(17, 34, 51);
    const int mode = state & 1 ? TRANSPARENT : OPAQUE;
    SetTextColor(dc, color);
    SetBkColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, mode);
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    HGDIOBJ font = GetCurrentObject(dc, OBJ_FONT);

    CheckMenuItem(popup, cornerRow, MF_BYPOSITION | (state & 1 ? MF_CHECKED : MF_UNCHECKED));
    EnableMenuItem(popup, cornerRow, MF_BYPOSITION | (state & 2 ? MF_GRAYED : MF_ENABLED));
    const UINT actual = GetMenuState(popup, cornerRow, MF_BYPOSITION);
    Check(actual != UINT(-1) && bool(actual & MF_CHECKED) == bool(state & 1) &&
          bool(actual & MF_GRAYED) == bool(state & 2), "native menu state");
    SendMessageW(popupWindow, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_NONCLIENT);
    GdiFlush();
    GetClipBox(dc, &actualClip);
    Check(GetTextColor(dc) == color && GetBkMode(dc) == mode &&
          GetBkColor(dc) == RGB(255, 255, 255) &&
          GetTextAlign(dc) == (TA_LEFT | TA_TOP | TA_NOUPDATECP) &&
          GetCurrentObject(dc, OBJ_FONT) == font &&
          EqualRect(&originalClip, &actualClip), "popup preserves the shared DC");
    for (UINT item : {0u, 1u, cornerRow, 4u}) {
        RECT row{};
        if (!Check(GetMenuItemRect(nullptr, popup, item, &row) != FALSE, "item rectangle")) continue;
        OffsetRect(&row, -bounds.left, -bounds.top);
        unsigned ink = 0;
        for (int y = row.top + 2; y < row.bottom - 2 && y < height; ++y)
            for (int x = row.left + 20; x < row.right - 12 && x < width; ++x) {
                if (x < 0 || y < 0) continue;
                const unsigned rgb = static_cast<const unsigned*>(pixels)[y * width + x];
                if (((rgb >> 16) & 255) + ((rgb >> 8) & 255) + (rgb & 255) < 600) ++ink;
            }
        Check(ink != 0, "text visible in Help menu");
        std::printf("opening=%u state=%u item=%u text_pixels=%u\n", openings, state, item, ink);
    }
    wchar_t path[1024]{};
    if (paints++ == 0 && GetEnvironmentVariableW(L"MMS_MENU_PAINT_OUTPUT", path, 1024)) {
        BITMAPFILEHEADER header{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(info.bmiHeader);
        header.bfSize = header.bfOffBits + width * height * 4;
        FILE* file = nullptr;
        if (_wfopen_s(&file, path, L"wb") == 0) {
            fwrite(&header, sizeof(header), 1, file);
            fwrite(&info.bmiHeader, sizeof(info.bmiHeader), 1, file);
            fwrite(pixels, 4, size_t(width) * height, file);
            fclose(file);
        }
    }
    SelectObject(dc, oldFont);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

LRESULT CALLBACK PopupOwner(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_INITMENUPOPUP && reinterpret_cast<HMENU>(wp) == popup) {
        ++openings;
        viewport_corner_menu::EnsureItem(app);
    }
    if (message == WM_MEASUREITEM || message == WM_DRAWITEM) ++unexpectedDraws;
    if (message == WM_COMMAND && !lp && !HIWORD(wp) &&
        viewport_corner_menu::HandleCommand(app, LOWORD(wp))) {
        ++routedClicks;
        return 0;
    }
    if (message == WM_TIMER && wp == 1) {
        KillTimer(window, 1);
        EnumThreadWindows(GetCurrentThreadId(), FindPopup, 0);
        if (Check(popupWindow != nullptr, "find native Help popup")) {
            const LONG_PTR before = GetWindowLongPtrW(popupWindow, GWLP_WNDPROC);
            for (unsigned state = 0; state < 4; ++state) CheckPopupPaint(state);
            CheckMenuItem(popup, cornerRow, MF_BYPOSITION | MF_UNCHECKED);
            EnableMenuItem(popup, cornerRow, MF_BYPOSITION | MF_ENABLED);
            Check(before && before == GetWindowLongPtrW(popupWindow, GWLP_WNDPROC),
                  "menu window procedure unchanged");
        }
        EndMenu();
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

bool InitialPopupChecks() {
    const HDESK previous = GetThreadDesktop(GetCurrentThreadId());
    wchar_t name[80];
    swprintf_s(name, L"mms-menu-test-%lu", GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        std::fprintf(stderr, "FAIL: private menu desktop unavailable: %lu\n", GetLastError());
        if (desktop) CloseDesktop(desktop);
        return false;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = PopupOwner;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MmsInitialPopupTest";
    RegisterClassW(&wc);
    HWND owner = CreateWindowW(wc.lpszClassName, L"", WS_POPUP,
                              0, 0, 480, 480, nullptr, nullptr, wc.hInstance, nullptr);
    HMENU bar = CreateMenu();
    popup = CreatePopupMenu();
    Check(owner && bar && popup && AppendMenuW(popup, MF_STRING, 201, L"About") &&
          AppendMenuW(popup, MF_STRING, 301, L"Remember folders") &&
          AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(popup), L"Help") &&
          SetMenu(owner, bar), "Help menu fixture");
    auto storage = std::make_unique<MMDApp>();
    app = storage.get();
    std::memset(&app->state, 0, sizeof(app->state));
    app->Hwnd() = owner;
    Check(viewport_corner_settings::Current() == viewport_tool_layout::kDefaultCorner,
          "fresh installation defaults to bottom right");
    viewport_corner_menu::EnsureItem(app);
    Check(AppendMenuW(popup, MF_STRING, nextCommand, L"NEXT MENU ITEM") != FALSE, "next item");
    for (int opening = 0; opening < 4 && valid; ++opening) {
        const auto current = static_cast<Corner>((opening + 3) % 4);
        for (auto language : {kUiChinese, kUiJapanese, kUiEnglish}) {
            app->EnglishUI() = language;
            viewport_corner_menu::EnsureItem(app);
            CheckLabel(current);
        }
        popupWindow = nullptr;
        if (!Check(SetTimer(owner, 1, 150, nullptr) != 0, "popup timer")) break;
        TrackPopupMenuEx(popup, TPM_RETURNCMD, 10, 10, owner, nullptr);
        KillTimer(owner, 1);
        Check(popupWindow && openings == opening + 1 && paints == openings * 4, "initial popup paint");
        Check(!viewport_corner_menu::HandleCommand(app, nextCommand) &&
              viewport_corner_settings::Current() == current, "unrelated command ignored");
        // Route the command of the row actually appended to Help.
        SendMessageW(owner, WM_COMMAND, GetMenuItemID(popup, cornerRow), 0);
        const auto next = static_cast<Corner>(opening);
        CheckLabel(next);
        Check(viewport_corner_settings::Current() == next, "corner advances immediately");
        viewport_corner_settings::Reload();
        Check(viewport_corner_settings::Current() == next, "corner survives settings reload");
    }
    Check(unexpectedDraws == 0 && routedClicks == 4 && paints == 16, "four native menu activations");
    std::printf("initial_popup openings=%u native_paints=%u owner_draws=%u routed=%u %s\n",
                openings, paints, unexpectedDraws, routedClicks, valid ? "PASS" : "FAIL");
    SetMenu(owner, nullptr);
    DestroyWindow(owner);
    app->Hwnd() = nullptr;
    DestroyMenu(bar);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    SetThreadDesktop(previous);
    CloseDesktop(desktop);
    return valid;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wcscmp(argv[1], L"--isolated") == 0)
        return InitialPopupChecks() ? 0 : 1;
    // Settings are scoped to the executable's directory. Use a fresh copy so
    // the four commands never read or overwrite another installation's data.
    namespace fs = std::filesystem;
    wchar_t executable[32768]{};
    if (!GetModuleFileNameW(nullptr, executable, 32768)) return 1;
    const auto root = fs::temp_directory_path() /
        (L"mms-menu-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    if (!fs::create_directory(root)) return 1;
    const auto child = root / L"menu_draw_state_tests.exe";
    fs::copy_file(executable, child);
    const auto result = _wspawnl(_P_WAIT, child.c_str(), (L"\"" + child.wstring() + L"\"").c_str(),
                                 L"--isolated", static_cast<const wchar_t*>(nullptr));
    fs::remove_all(root);
    return result == 0 ? 0 : 1;
}
