#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "about_dialog.hpp"
#include "native_dialog_backdrop.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/ui_scale.hpp"

#include <Windows.h>
#include <cstddef>
#include <iterator>
#include <vector>

namespace mikumikustudio::about_dialog {
namespace {

constexpr int kTitleControl = 1001;
constexpr int kOriginControl = 1002;
constexpr int kLicensesHeading = 1003;
constexpr int kLicenseList = 1004;
constexpr int kLicenseText = 1005;

constexpr const wchar_t* kBulletLicense =
    L"Bullet Continuous Collision Detection and Physics Library\r\n"
    L"http://bulletphysics.org\r\n"
    L"\r\n"
    L"Bullet 2.75 (Copyright (c) 2003-2006 Erwin Coumans) / Bullet3\r\n"
    L"zlib License\r\n"
    L"\r\n"
    L"This software is provided 'as-is', without any express or implied warranty.\r\n"
    L"In no event will the authors be held liable for any damages arising from the use of this software.\r\n"
    L"Permission is granted to anyone to use this software for any purpose,\r\n"
    L"including commercial applications, and to alter it and redistribute it freely,\r\n"
    L"subject to the following restrictions:\r\n"
    L"\r\n"
    L"1. The origin of this software must not be misrepresented; you must not claim that you wrote the original software. If you use this software in a product, an acknowledgment in the product documentation would be appreciated but is not required.\r\n"
    L"2. Altered source versions must be plainly marked as such, and must not be misrepresented as being the original software.\r\n"
    L"3. This notice may not be removed or altered from any source distribution.";

constexpr const wchar_t* kMinHookLicense =
    L"MinHook - The Minimalistic API Hooking Library for x64/x86\r\n"
    L"Copyright (C) 2009-2017 Tsuda Kageyu.\r\n"
    L"All rights reserved.\r\n"
    L"\r\n"
    L"Redistribution and use in source and binary forms, with or without\r\n"
    L"modification, are permitted provided that the following conditions\r\n"
    L"are met:\r\n"
    L"\r\n"
    L" 1. Redistributions of source code must retain the above copyright\r\n"
    L"    notice, this list of conditions and the following disclaimer.\r\n"
    L" 2. Redistributions in binary form must reproduce the above copyright\r\n"
    L"    notice, this list of conditions and the following disclaimer in the\r\n"
    L"    documentation and/or other materials provided with the distribution.\r\n"
    L"\r\n"
    L"THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS\r\n"
    L"\"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED\r\n"
    L"TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A\r\n"
    L"PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER\r\n"
    L"OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,\r\n"
    L"EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,\r\n"
    L"PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR\r\n"
    L"PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF\r\n"
    L"LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING\r\n"
    L"NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS\r\n"
    L"SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.\r\n"
    L"\r\n"
    L"================================================================================\r\n"
    L"Portions of this software are Copyright (c) 2008-2009, Vyacheslav Patkov.\r\n"
    L"================================================================================\r\n"
    L"Hacker Disassembler Engine 32 C / Hacker Disassembler Engine 64 C\r\n"
    L"Copyright (c) 2008-2009, Vyacheslav Patkov.\r\n"
    L"All rights reserved.\r\n"
    L"\r\n"
    L"Redistribution and use in source and binary forms, with or without\r\n"
    L"modification, are permitted provided that the following conditions\r\n"
    L"are met:\r\n"
    L"\r\n"
    L" 1. Redistributions of source code must retain the above copyright\r\n"
    L"    notice, this list of conditions and the following disclaimer.\r\n"
    L" 2. Redistributions in binary form must reproduce the above copyright\r\n"
    L"    notice, this list of conditions and the following disclaimer in the\r\n"
    L"    documentation and/or other materials provided with the distribution.\r\n"
    L"\r\n"
    L"THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS\r\n"
    L"\"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED\r\n"
    L"TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A\r\n"
    L"PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR\r\n"
    L"CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,\r\n"
    L"EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,\r\n"
    L"PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR\r\n"
    L"PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF\r\n"
    L"LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING\r\n"
    L"NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS\r\n"
    L"SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.";

constexpr const wchar_t* kFxaaLicense =
    L"NVIDIA FXAA 3.11\r\n"
    L"Copyright (c) 2014, NVIDIA CORPORATION. All rights reserved.\r\n"
    L"\r\n"
    L"Redistribution and use in source and binary forms, with or without\r\n"
    L"modification, are permitted provided that the following conditions\r\n"
    L"are met:\r\n"
    L" * Redistributions of source code must retain the above copyright\r\n"
    L"   notice, this list of conditions and the following disclaimer.\r\n"
    L" * Redistributions in binary form must reproduce the above copyright\r\n"
    L"   notice, this list of conditions and the following disclaimer in the\r\n"
    L"   documentation and/or other materials provided with the distribution.\r\n"
    L" * Neither the name of NVIDIA CORPORATION nor the names of its\r\n"
    L"   contributors may be used to endorse or promote products derived\r\n"
    L"   from this software without specific prior written permission.\r\n"
    L"\r\n"
    L"THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ``AS IS'' AND ANY\r\n"
    L"EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE\r\n"
    L"IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR\r\n"
    L"PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR\r\n"
    L"CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,\r\n"
    L"EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,\r\n"
    L"PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR\r\n"
    L"PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY\r\n"
    L"OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT\r\n"
    L"(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE\r\n"
    L"OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.";

constexpr const wchar_t* kSmaaLicense =
    L"SMAA (Enhanced Subpixel Morphological Antialiasing)\r\n"
    L"Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)\r\n"
    L"Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)\r\n"
    L"Copyright (C) 2013 Belen Masia (bmasia@unizar.es)\r\n"
    L"Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)\r\n"
    L"Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)\r\n"
    L"\r\n"
    L"Permission is hereby granted, free of charge, to any person obtaining a copy\r\n"
    L"this software and associated documentation files (the \"Software\"), to deal in\r\n"
    L"the Software without restriction, including without limitation the rights to\r\n"
    L"use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of\r\n"
    L"the Software, and to permit persons to whom the Software is furnished to do so,\r\n"
    L"subject to the following conditions:\r\n"
    L"\r\n"
    L"The above copyright notice and this permission notice shall be included in all\r\n"
    L"copies or substantial portions of the Software. As clarification, there is no\r\n"
    L"requirement that the copyright notice and permission be included in binary\r\n"
    L"distributions of the Software.\r\n"
    L"\r\n"
    L"THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\r\n"
    L"IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS\r\n"
    L"FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR\r\n"
    L"COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER\r\n"
    L"IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN\r\n"
    L"CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.";

#if !MMD_ORIGINAL_PROFILE
constexpr const wchar_t* kAlembicLicense =
    L"Alembic 1.8.8\r\n"
    L"TM & (C) 2009-2015 Lucasfilm Entertainment Company Ltd. or Lucasfilm Ltd.\r\n"
    L"All rights reserved.\r\n"
    L"\r\n"
    L"Industrial Light & Magic, ILM and the Bulb and Gear design logo are all\r\n"
    L"registered trademarks or service marks of Lucasfilm Ltd.\r\n"
    L"\r\n"
    L"(C) 2009-2015 Sony Pictures Imageworks Inc.  All rights reserved.\r\n"
    L"\r\n"
    L"Redistribution and use in source and binary forms, with or without\r\n"
    L"modification, are permitted provided that the following conditions are\r\n"
    L"met:\r\n"
    L"* Redistributions of source code must retain the above copyright\r\n"
    L"notice, this list of conditions and the following disclaimer.\r\n"
    L"* Redistributions in binary form must reproduce the above\r\n"
    L"copyright notice, this list of conditions and the following disclaimer\r\n"
    L"in the documentation and/or other materials provided with the\r\n"
    L"distribution.\r\n"
    L"* Neither the name of Industrial Light & Magic nor the names of\r\n"
    L"its contributors may be used to endorse or promote products derived\r\n"
    L"from this software without specific prior written permission.\r\n"
    L"\r\n"
    L"THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS\r\n"
    L"\"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT\r\n"
    L"LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR\r\n"
    L"A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT\r\n"
    L"OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,\r\n"
    L"SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT\r\n"
    L"LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,\r\n"
    L"DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY\r\n"
    L"THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT\r\n"
    L"(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE\r\n"
    L"OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.\r\n"
    L"\r\n"
    L"-------------------------------------------------------------------------------\r\n"
    L"ALEMBIC ATTACHMENT A - REQUIRED NOTICES FOR DISTRIBUTION\r\n"
    L"\r\n"
    L"Boost C++ Libraries\r\n"
    L"Boost Software License - Version 1.0 - August 17th, 2003\r\n"
    L"Permission is hereby granted, free of charge, to any person or organization\r\n"
    L"obtaining a copy of the software and accompanying documentation covered by this\r\n"
    L"license (the \"Software\") to use, reproduce, display, distribute, execute, and\r\n"
    L"transmit the Software, and to prepare derivative works of the Software, and to\r\n"
    L"permit third-parties to whom the Software is furnished to do so, all subject to\r\n"
    L"the following:\r\n"
    L"\r\n"
    L"The copyright notices in the Software and this entire statement, including the\r\n"
    L"above license grant, this restriction and the following disclaimer, must be\r\n"
    L"included in all copies of the Software, in whole or in part, and all derivative\r\n"
    L"works of the Software, unless such copies or derivative works are solely in the\r\n"
    L"form of machine-executable object code generated by a source language processor.\r\n"
    L"\r\n"
    L"THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\r\n"
    L"IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\r\n"
    L"FITNESS FOR A PARTICULAR PURPOSE, TITLE AND NON-INFRINGEMENT. IN NO EVENT SHALL\r\n"
    L"THE COPYRIGHT HOLDERS OR ANYONE DISTRIBUTING THE SOFTWARE BE LIABLE FOR ANY\r\n"
    L"DAMAGES OR OTHER LIABILITY, WHETHER IN CONTRACT, TORT OR OTHERWISE, ARISING\r\n"
    L"FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN\r\n"
    L"THE SOFTWARE.";

constexpr const wchar_t* kImathLicense =
    L"Imath 3.2.2\r\n"
    L"Copyright Contributors to the OpenEXR Project. All rights reserved.\r\n"
    L"\r\n"
    L"Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:\r\n"
    L"\r\n"
    L"1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.\r\n"
    L"\r\n"
    L"2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.\r\n"
    L"\r\n"
    L"3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products derived from this software without specific prior written permission.\r\n"
    L"\r\n"
    L"THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.";

constexpr const wchar_t* kUfbxLicense =
    L"ufbx 0.23.1\r\n"
    L"Dual-licensed under MIT License or Public Domain (The Unlicense).\r\n"
    L"\r\n"
    L"ALTERNATIVE A - MIT License\r\n"
    L"Copyright (c) 2020 Samuli Raivio\r\n"
    L"\r\n"
    L"Permission is hereby granted, free of charge, to any person obtaining a copy of\r\n"
    L"this software and associated documentation files (the \"Software\"), to deal in\r\n"
    L"the Software without restriction, including without limitation the rights to\r\n"
    L"use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of\r\n"
    L"the Software, and to permit persons to whom the Software is furnished to do\r\n"
    L"so, subject to the following conditions:\r\n"
    L"The above copyright notice and this permission notice shall be included in all\r\n"
    L"copies or substantial portions of the Software.\r\n"
    L"THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\r\n"
    L"IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\r\n"
    L"FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\r\n"
    L"AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\r\n"
    L"LIABILITY, WHETHER IN CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN\r\n"
    L"CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.\r\n"
    L"\r\n"
    L"ALTERNATIVE B - Public Domain (www.unlicense.org)\r\n"
    L"This is free and unencumbered software released into the public domain.";
#endif

constexpr LicenseEntry kLicenses[] = {
    {L"Bullet Physics", kBulletLicense},
    {L"MinHook", kMinHookLicense},
    {L"NVIDIA FXAA", kFxaaLicense},
    {L"SMAA", kSmaaLicense},
#if !MMD_ORIGINAL_PROFILE
    {L"Alembic", kAlembicLicense},
    {L"Imath", kImathLicense},
    {L"ufbx", kUfbxLicense},
#endif
};

struct DialogState {
    unsigned language = kUiEnglish;
    int initialSelection = 0;
    HFONT titleFont = nullptr;
};

void ApplySelectedLicense(HWND dialog) {
    const HWND list = GetDlgItem(dialog, kLicenseList);
    const HWND edit = GetDlgItem(dialog, kLicenseText);
    if (!list || !edit) return;
    std::size_t count = 0;
    const LicenseEntry* entries = Licenses(&count);
    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (sel < 0 || static_cast<std::size_t>(sel) >= count) sel = 0;
    SetWindowTextW(edit, count > 0 ? entries[sel].text : L"");
    SendMessageW(edit, EM_SETSEL, 0, 0);
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
}

INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<DialogState*>(lp);
        SetWindowLongPtrW(dialog, DWLP_USER, lp);
        const unsigned lang = state ? state->language : kUiEnglish;
        SetWindowTextW(dialog, DialogTitle(lang));

        const auto baseFont = reinterpret_cast<HFONT>(SendMessageW(dialog, WM_GETFONT, 0, 0));
        if (state && baseFont) {
            LOGFONTW lf{};
            if (GetObjectW(baseFont, sizeof(lf), &lf)) {
                lf.lfWeight = FW_SEMIBOLD;
                lf.lfHeight = MulDiv(lf.lfHeight, 6, 5);
                state->titleFont = CreateFontIndirectW(&lf);
            }
        }

        const auto createControl = [&](int id, DWORD exStyle, const wchar_t* cls, DWORD style,
                                       const wchar_t* text, int x, int y, int w, int h,
                                       HFONT font) -> HWND {
            RECT rect{x, y, x + w, y + h};
            MapDialogRect(dialog, &rect);
            HWND child = CreateWindowExW(
                exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                dialog, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            if (child && font) {
                SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            }
            return child;
        };

        createControl(kTitleControl, 0, L"STATIC", SS_LEFT | SS_NOPREFIX,
                      ProductLine(), 10, 10, 340, 14,
                      (state && state->titleFont) ? state->titleFont : baseFont);
        createControl(kOriginControl, 0, L"STATIC", SS_LEFT | SS_NOPREFIX,
                      OriginLine(lang), 10, 26, 340, 12, baseFont);
        createControl(kLicensesHeading, 0, L"STATIC", SS_LEFT | SS_NOPREFIX,
                      LicensesLabel(lang), 10, 44, 340, 11, baseFont);

        const HWND list = createControl(
            kLicenseList, WS_EX_CLIENTEDGE, L"LISTBOX",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            L"", 10, 58, 96, 156, baseFont);
        createControl(
            kLicenseText, WS_EX_CLIENTEDGE, L"EDIT",
            WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            L"", 112, 58, 238, 156, baseFont);
        createControl(IDOK, 0, L"BUTTON", WS_TABSTOP | BS_DEFPUSHBUTTON,
                      OkLabel(lang), 286, 222, 64, 18, baseFont);

        std::size_t count = 0;
        const LicenseEntry* entries = Licenses(&count);
        for (std::size_t i = 0; i < count; ++i) {
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entries[i].name));
        }
        int sel = state ? state->initialSelection : 0;
        if (sel < 0 || static_cast<std::size_t>(sel) >= count) sel = 0;
        if (count > 0) {
            SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(sel), 0);
        }
        ApplySelectedLicense(dialog);

        SendMessageW(dialog, DM_SETDEFID, IDOK, 0);
        SetFocus(GetDlgItem(dialog, IDOK));
        native_dialog_backdrop::Attach(dialog, ui_scale::Percent());
        return FALSE;
    }
    if (message == WM_DESTROY) {
        if (state && state->titleFont) {
            DeleteObject(state->titleFont);
            state->titleFont = nullptr;
        }
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const WORD id = LOWORD(wp);
        const WORD code = HIWORD(wp);
        if (id == kLicenseList && code == LBN_SELCHANGE) {
            ApplySelectedLicense(dialog);
            return TRUE;
        }
        if (id == IDOK || id == IDCANCEL) {
            EndDialog(dialog, id);
            return TRUE;
        }
    }
    if (message == WM_CLOSE) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

std::vector<WORD> BuildTemplate() {
    std::vector<WORD> data((sizeof(DLGTEMPLATE) + 1) / 2, 0);
    auto* dlg = reinterpret_cast<DLGTEMPLATE*>(data.data());
    dlg->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER;
    dlg->cx = 360;
    dlg->cy = 248;
    data.insert(data.end(), {0, 0, 0, 9}); // no menu, default class, empty title, 9pt
    const wchar_t font[] = L"Segoe UI";
    data.insert(data.end(), font, font + std::size(font));
    return data;
}

} // namespace

const wchar_t* DialogTitle(unsigned language) {
    return language == kUiChinese ? L"关于 MikuMikuStudio"
         : language == kUiJapanese ? L"MikuMikuStudio について"
                                   : L"About MikuMikuStudio";
}

const wchar_t* ProductLine() {
    return L"MikuMikuStudio Ver.9.32 (DirectX9 Version)";
}

const wchar_t* OriginLine(unsigned language) {
    return language == kUiChinese ? L"本软件基于樋口优的 MikuMikuDance 改造。"
         : language == kUiJapanese ? L"本ソフトウェアは樋口優氏の MikuMikuDance をベースに改造されています。"
                                   : L"Based on MikuMikuDance by Yu Higuchi.";
}

const wchar_t* LicensesLabel(unsigned language) {
    return language == kUiChinese ? L"第三方开源组件许可（仅含本体）"
         : language == kUiJapanese ? L"サードパーティ製オープンソースライセンス（本体のみ）"
                                   : L"Third-Party Open-Source Licenses (Host Only)";
}

const wchar_t* OkLabel(unsigned language) {
    return language == kUiChinese ? L"确定" : L"OK";
}

const LicenseEntry* Licenses(std::size_t* count) {
    if (count) *count = std::size(kLicenses);
    return kLicenses;
}

int BulletLicenseIndex() {
    return 0;
}

void Show(MMDApp* app, HWND owner, int initialSelection) {
    DialogState state{};
    state.language = app ? app->EnglishUI() : kUiEnglish;
    state.initialSelection = initialSelection;
    auto tpl = BuildTemplate();
    DialogBoxIndirectParamW(
        GetModuleHandleW(nullptr),
        reinterpret_cast<const DLGTEMPLATE*>(tpl.data()),
        owner,
        DialogProc,
        reinterpret_cast<LPARAM>(&state));
}

} // namespace mikumikustudio::about_dialog
