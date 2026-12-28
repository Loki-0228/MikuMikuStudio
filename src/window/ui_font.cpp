// ===========================================================================
// VA 0x00466D20 phases 21-23 - CreateUiFont  (from sub_466D20)
// ===========================================================================
// Exact port of the font phase inside UI control creation (verified in the
// raw Ghidra listing at lines ~1700-1760 of fcn_00466d20.c):
//
//   SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, 0x154, &metrics, 0)
//   copy lfMessageFont (15 dwords) -> this+656508
//   english = *(byte*)(this+658252)
//   hFont = CreateFontA(
//       english ? 13 : 12,          // height (MS PGothic 12 / Tahoma 13)
//       0, 0, 0, 400,               // FW_NORMAL
//       0, 0, 0,
//       0x80,                       // SHIFTJIS_CHARSET
//       0, 0, 2,                    // PROOF_QUALITY
//       0x31,                       // FIXED_PITCH | FF_MODERN
//       english ? "Tahoma" : "MS PGothic")
//   this+656572 = hFont
//   ... every subsequent control creation issues
//       SendMessageA(ctrl, WM_SETFONT, hFont, TRUE)
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <algorithm>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/ui_scale.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/ui_control_layout.hpp"
#endif
namespace mikumikustudio {

void CreateUiFont(MMDApp* app, HWND hwnd) {
    auto& s = *app;

    NONCLIENTMETRICSA metrics;                                    // 0x467A47
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoA(SPI_GETNONCLIENTMETRICS /*0x29*/, 0x154,
                          &metrics, 0);
    // lfMessageFont copy (15 dwords = 60 bytes) -> this+656508
    std::memcpy(s.state.logFont,
                &metrics.lfMessageFont, sizeof(LOGFONTA));

    const unsigned char language = s.EnglishUI();
    const int slot = language <= kUiChinese ? language : kUiJapanese;
    // Keep these three shared fonts alive: modeless panels may still borrow a
    // previous language's font when the main window switches language.
    static HFONT fonts[3]{};
    if (!fonts[slot]) fonts[slot] = CreateFontW(
        slot == kUiChinese ? -12 : slot == kUiJapanese ? 12 : 13,
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, PROOF_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        slot == kUiChinese ? L"Microsoft YaHei UI"
        : slot == kUiEnglish ? L"Tahoma" : L"MS PGothic");
    s.state.hFontUI = fonts[slot];

}

namespace {
bool KeepClassFont(int id) {
    // Original sends WM_SETFONT immediately after each creation site.  The
    // frame edit and its six navigation buttons retain their class default.
    switch (id) {
    case 417:
    case 418:
    case 419:
    case 532:
    case 533:
    case 558:
    case 559:
        return true;
    default:
        return false;
    }
}
}

HFONT UiFontForControl(MMDApp* app, HWND control, int id) {
    if (!app || !control || KeepClassFont(id)) return nullptr;
    HFONT font = app->state.hFontUI;
    const bool compactChineseCombo =
        id == panel::kIkChainCombo ||
        id == panel::kMorphCombo0 || id == panel::kMorphCombo1 ||
        id == panel::kMorphCombo2 || id == panel::kMorphCombo3;
    if (compactChineseCombo && app->EnglishUI() == kUiChinese) {
        // Use cell height here. The normal Chinese character height makes
        // the closed combo taller than its 22 px row (or touch the first IK radio).
        static HFONT compactComboFont = CreateFontW(14, 0, 0, 0,
            FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, PROOF_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        if (compactComboFont) return compactComboFont;
    }
    wchar_t className[32]{};
    GetClassNameW(control, className, 32);
    if (_wcsicmp(className, L"Edit") == 0) {
        // Numeric fields are only 14px high. YaHei's 12px glyphs
        // require a 17px cell, so keep their digits in a 13px cell.
        static HFONT numericFont = CreateFontW(13, 0, 0, 0,
            FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, PROOF_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
        if (numericFont) font = numericFont;
    }
    return font;
}

void ApplyUiFontToControl(MMDApp* app, HWND control, int id) {
    if (!control || KeepClassFont(id)) return;
    const auto font = UiFontForControl(app, control, id);
#if MMD_ORIGINAL_PROFILE
    SendMessageA(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
#else
    ui::SetLayoutFont(control, font);
#endif
}

void ApplyTemplateUiFont(MMDApp* app, HWND control, int percent, int buttonWidth) {
#if !MMD_ORIGINAL_PROFILE
    if (!control) return;
    // Each shared base font and percentage has a stable handle for controls
    // that may keep borrowing it when another window changes layout.
    struct FontEntry { HFONT base; int percent; HFONT scaled; };
    static std::vector<FontEntry> fonts;
    const int id = GetDlgCtrlID(control);
    const HFONT unscaled = UiFontForControl(app, control, id);
    const HFONT base = KeepClassFont(id)
        ? static_cast<HFONT>(GetStockObject(SYSTEM_FONT)) : unscaled;
    if (!base) return;
    const auto current = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    bool owned = current == unscaled;
    for (const auto& entry : fonts)
        if (entry.scaled == current) owned = true;
    if (!owned) return;
    if (buttonWidth > 0) {
        wchar_t type[16]{}, text[256]{};
        GetClassNameW(control, type, 16);
        const int length = _wcsicmp(type, L"Button") == 0 ? GetWindowTextW(control, text, 256) : 0;
        if (length > 0) {
            const LONG fullStyle = GetWindowLongW(control, GWL_STYLE);
            const auto style = fullStyle & BS_TYPEMASK;
            const bool isGroup = (style == BS_GROUPBOX);
            const bool isPushLike = (fullStyle & BS_PUSHLIKE) != 0;
            const bool isCheck = !isPushLike &&
                ((style >= BS_CHECKBOX && style <= BS_AUTO3STATE) || style == BS_AUTORADIOBUTTON);
            if (!isGroup) {
                const auto dc = GetDC(control);
                if (dc) {
                    RECT rc{};
                    GetClientRect(control, &rc);
                    const int paddingX = isCheck ? GetSystemMetrics(SM_CXMENUCHECK) + 5 : 6;
                    const int availW = std::max(1, buttonWidth - paddingX);
                    const int availH = std::max(1, static_cast<int>(rc.bottom - rc.top) - 2);
                    const auto measurePercent = [&](int targetPct, bool wrap) -> bool {
                        LOGFONTW lf{};
                        if (GetObjectW(base, sizeof(lf), &lf) != sizeof(lf)) return false;
                        lf.lfHeight = MulDiv(lf.lfHeight, targetPct, 100);
                        lf.lfWidth = MulDiv(lf.lfWidth, targetPct, 100);
                        if (lf.lfHeight == 0) lf.lfHeight = -1;
                        HFONT testFont = CreateFontIndirectW(&lf);
                        if (!testFont) return false;
                        const auto prev = SelectObject(dc, testFont);
                        RECT calc{0, 0, availW, 0};
                        const UINT flags = wrap
                            ? (DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX)
                            : (DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                        DrawTextW(dc, text, length, &calc, flags);
                        SelectObject(dc, prev);
                        DeleteObject(testFont);
                        return (calc.right - calc.left) <= availW &&
                               (!wrap || (calc.bottom - calc.top) <= availH);
                    };

                    int bestSingle = 55;
                    if (measurePercent(percent, false)) {
                        bestSingle = percent;
                    } else {
                        int lo = 55, hi = percent - 1;
                        while (lo <= hi) {
                            const int mid = (lo + hi) / 2;
                            if (measurePercent(mid, false)) {
                                bestSingle = mid;
                                lo = mid + 1;
                            } else {
                                hi = mid - 1;
                            }
                        }
                    }

                    bool useWrap = false;
                    int chosen = bestSingle;
                    const bool canWrap = !isCheck && availH >= 16 && (wcschr(text, L' ') || wcschr(text, L'-') || wcschr(text, L'\n'));
                    if (bestSingle < percent && canWrap) {
                        int bestWrap = 0;
                        int lo = bestSingle + 1, hi = percent;
                        while (lo <= hi) {
                            const int mid = (lo + hi) / 2;
                            if (measurePercent(mid, true)) {
                                bestWrap = mid;
                                lo = mid + 1;
                            } else {
                                hi = mid - 1;
                            }
                        }
                        if (bestWrap > bestSingle) {
                            chosen = bestWrap;
                            useWrap = true;
                        }
                    }

                    if (!isCheck) {
                        const bool hasMulti = (fullStyle & BS_MULTILINE) != 0;
                        if (useWrap && !hasMulti) {
                            SetWindowLongW(control, GWL_STYLE, fullStyle | BS_MULTILINE);
                            InvalidateRect(control, nullptr, TRUE);
                        } else if (!useWrap && hasMulti) {
                            SetWindowLongW(control, GWL_STYLE, fullStyle & ~BS_MULTILINE);
                            InvalidateRect(control, nullptr, TRUE);
                        }
                    }
                    percent = std::min(percent, chosen);
                    ReleaseDC(control, dc);
                }
            }
        }
    }
    if (percent == 100) {
        ui::SetLayoutFont(control, unscaled);
        return;
    }
    for (const auto& entry : fonts) {
        if (entry.base == base && entry.percent == percent) {
            ui::SetLayoutFont(control, entry.scaled);
            return;
        }
    }
    LOGFONTW data{};
    if (GetObjectW(base, sizeof data, &data) != sizeof data) return;
    data.lfHeight = MulDiv(data.lfHeight, percent, 100);
    data.lfWidth = MulDiv(data.lfWidth, percent, 100);
    if (const HFONT scaled = CreateFontIndirectW(&data)) {
        fonts.push_back({base, percent, scaled});
        ui::SetLayoutFont(control, scaled);
    }
#endif
}

}  // namespace mikumikustudio
