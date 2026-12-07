#pragma once

#include <Windows.h>
#include <cstddef>

namespace mikumikustudio {
class MMDApp;

namespace about_dialog {

struct LicenseEntry {
    const wchar_t* name;
    const wchar_t* text;
};

const wchar_t* DialogTitle(unsigned language);
const wchar_t* ProductLine();
const wchar_t* OriginLine(unsigned language);
const wchar_t* LicensesLabel(unsigned language);
const wchar_t* OkLabel(unsigned language);

const LicenseEntry* Licenses(std::size_t* count);
int BulletLicenseIndex();

void Show(MMDApp* app, HWND owner, int initialSelection = 0);

} // namespace about_dialog
} // namespace mikumikustudio
