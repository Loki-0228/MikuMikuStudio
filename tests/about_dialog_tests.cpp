#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "../src/window/about_dialog.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_language.hpp"

#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>

using namespace mikumikustudio;

namespace {

int gFailures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::printf("FAIL: %s\n", msg);
        ++gFailures;
    }
}

bool Contains(const wchar_t* haystack, const wchar_t* needle) {
    return haystack != nullptr && needle != nullptr && std::wcsstr(haystack, needle) != nullptr;
}

const about_dialog::LicenseEntry* FindLicense(const wchar_t* name) {
    std::size_t count = 0;
    const auto* entries = about_dialog::Licenses(&count);
    for (std::size_t i = 0; i < count; ++i) {
        if (entries[i].name && std::wcscmp(entries[i].name, name) == 0)
            return &entries[i];
    }
    return nullptr;
}

int TopLevelWithCommand(HMENU bar, UINT command) {
    const int n = GetMenuItemCount(bar);
    for (int i = 0; i < n; ++i) {
        HMENU sub = GetSubMenu(bar, i);
        if (sub && GetMenuState(sub, command, MF_BYCOMMAND) != UINT(-1))
            return i;
    }
    return -1;
}

} // namespace

int main() {
    // 1. Trilingual attribution copy: derived from Yu Higuchi's MMD, no new author names.
    const wchar_t* zh = about_dialog::OriginLine(kUiChinese);
    const wchar_t* en = about_dialog::OriginLine(kUiEnglish);
    const wchar_t* ja = about_dialog::OriginLine(kUiJapanese);

    Check(Contains(zh, L"樋口优") && Contains(zh, L"MikuMikuDance") && Contains(zh, L"改造"),
          "Chinese origin line states based on Yu Higuchi's MikuMikuDance");
    Check(Contains(en, L"Yu Higuchi") && Contains(en, L"MikuMikuDance") && !Contains(en, L"programmed by"),
          "English origin line states based on Yu Higuchi's MikuMikuDance without 'programmed by'");
    Check(Contains(ja, L"樋口優") && Contains(ja, L"MikuMikuDance") && !Contains(ja, L"programmed by"),
          "Japanese origin line states based on Yu Higuchi's MikuMikuDance without 'programmed by'");

    // 2. Host-only third-party licenses, including Bullet.
    std::size_t count = 0;
    const auto* entries = about_dialog::Licenses(&count);
    Check(entries != nullptr && count >= 4, "host license table populated");
    const int bulletIdx = about_dialog::BulletLicenseIndex();
    Check(bulletIdx >= 0 && static_cast<std::size_t>(bulletIdx) < count,
          "Bullet license index in range");
    if (bulletIdx >= 0 && static_cast<std::size_t>(bulletIdx) < count) {
        Check(std::wcscmp(entries[bulletIdx].name, L"Bullet Physics") == 0,
              "BulletPhysics entry at BulletLicenseIndex");
        Check(Contains(entries[bulletIdx].text, L"zlib") &&
                  Contains(entries[bulletIdx].text, L"bulletphysics.org"),
              "Bullet entry contains zlib license text");
    }

    const auto* minhook = FindLicense(L"MinHook");
    Check(minhook && Contains(minhook->text, L"Tsuda Kageyu") &&
              Contains(minhook->text, L"Vyacheslav Patkov"),
          "MinHook + HDE license present");

    const auto* fxaa = FindLicense(L"NVIDIA FXAA");
    Check(fxaa && Contains(fxaa->text, L"NVIDIA CORPORATION"), "NVIDIA FXAA license present");

    const auto* smaa = FindLicense(L"SMAA");
    Check(smaa && Contains(smaa->text, L"Jorge Jimenez"), "SMAA license present");

#if !MMD_ORIGINAL_PROFILE
    const auto* alembic = FindLicense(L"Alembic");
    Check(alembic && Contains(alembic->text, L"Lucasfilm") &&
              Contains(alembic->text, L"Boost Software License"),
          "Alembic + Attachment A license present in full profile");

    const auto* imath = FindLicense(L"Imath");
    Check(imath && Contains(imath->text, L"OpenEXR"), "Imath license present in full profile");

    const auto* ufbx = FindLicense(L"ufbx");
    Check(ufbx && Contains(ufbx->text, L"Samuli Raivio"), "ufbx license present in full profile");
#else
    Check(FindLicense(L"Alembic") == nullptr, "Alembic omitted in mmd932 profile");
    Check(FindLicense(L"Imath") == nullptr, "Imath omitted in mmd932 profile");
    Check(FindLicense(L"ufbx") == nullptr, "ufbx omitted in mmd932 profile");
#endif

    // 3. No plugin-only licenses in host About dialog.
    for (std::size_t i = 0; i < count; ++i) {
        Check(!Contains(entries[i].text, L"oigami"), "no mmdplugin/first-person-camera license in host About");
        Check(!Contains(entries[i].text, L"MikuMikuShaders"), "no first-person-camera license in host About");
        Check(!Contains(entries[i].text, L"PhysX"), "no PhysX plugin license in host About");
        Check(!Contains(entries[i].text, L"PPF-Bone"), "no PPF-Bone plugin license in host About");
    }

    // 4. Legacy Physics -> About physical engine (267) is removed from menu bar.
    HINSTANCE instance = GetModuleHandleW(nullptr);
    HMENU menu = LoadMenuW(instance, L"SAMPLE02E");
    Check(menu != nullptr, "SAMPLE02E menu loads");
    if (menu) {
        HWND hwnd = CreateWindowExW(0, L"STATIC", L"about-test", WS_OVERLAPPEDWINDOW,
                                    0, 0, 100, 100, nullptr, menu, instance, nullptr);
        Check(hwnd != nullptr, "hidden host window created");
        if (hwnd) {
            auto app = std::make_unique<MMDApp>();
            app->state.hwnd = hwnd;
            app->HInstance() = instance;
            app->EnglishUI() = kUiChinese;
            RefreshMenuLanguage(app.get());

            const int helpIdx = TopLevelWithCommand(menu, 201);
            const int physIdx = TopLevelWithCommand(menu, 269);
            Check(helpIdx >= 0, "Help -> About (201) preserved");
            Check(physIdx >= 0, "Physics popup preserved");
            if (physIdx >= 0) {
                HMENU phys = GetSubMenu(menu, physIdx);
                Check(GetMenuState(phys, 267, MF_BYCOMMAND) == UINT(-1),
                      "legacy Physics -> About physical engine (267) removed from menu");
                const int itemCount = GetMenuItemCount(phys);
                if (itemCount > 0) {
                    MENUITEMINFOW last{};
                    last.cbSize = sizeof(last);
                    last.fMask = MIIM_FTYPE;
                    Check(GetMenuItemInfoW(phys, static_cast<UINT>(itemCount - 1), TRUE, &last) &&
                              (last.fType & MFT_SEPARATOR) == 0,
                          "no dangling trailing separator in Physics menu");
                }
            }
            DestroyWindow(hwnd);
        } else {
            DestroyMenu(menu);
        }
    }

    if (gFailures != 0) {
        std::printf("about_dialog_tests: %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("about_dialog_tests: PASS\n");
    return 0;
}
