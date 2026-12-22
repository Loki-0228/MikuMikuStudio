// Exercise the dialog's real copy path without replacing the user's clipboard.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <string>

namespace {
HWND clipboardOwner{};
HGLOBAL clipboardText{};
bool opened{}, emptied{};

BOOL OpenLocalClipboard(HWND owner) {
    if (opened || !IsWindow(owner)) return FALSE;
    clipboardOwner = owner;
    opened = true;
    emptied = false;
    return TRUE;
}
BOOL EmptyLocalClipboard() {
    if (!opened) return FALSE;
    if (clipboardText) GlobalFree(clipboardText);
    clipboardText = nullptr;
    emptied = true;
    return TRUE;
}
HANDLE SetLocalClipboardData(UINT format, HANDLE data) {
    if (!opened || !emptied || format != CF_UNICODETEXT || clipboardText) return nullptr;
    clipboardText = static_cast<HGLOBAL>(data);
    return data;
}
BOOL CloseLocalClipboard() {
    if (!opened) return FALSE;
    opened = false;
    return TRUE;
}
}

std::wstring TakeCopiedReport(HWND owner) {
    std::wstring text;
    if (!opened && clipboardOwner == owner && clipboardText) {
        if (auto* data = static_cast<const wchar_t*>(GlobalLock(clipboardText))) {
            const auto count = GlobalSize(clipboardText) / sizeof(wchar_t);
            const auto length = wcsnlen(data, count);
            if (length < count) text.assign(data, length);
            GlobalUnlock(clipboardText);
        }
    }
    if (clipboardText) GlobalFree(clipboardText);
    clipboardText = nullptr;
    return text;
}

#define OpenClipboard OpenLocalClipboard
#define EmptyClipboard EmptyLocalClipboard
#define SetClipboardData SetLocalClipboardData
#define CloseClipboard CloseLocalClipboard
#include "../src/window/frame_rate_dialog.cpp"
