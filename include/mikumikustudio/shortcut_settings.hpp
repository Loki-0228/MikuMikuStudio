#pragma once
#include <Windows.h>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace shortcut_settings {
// Text arrays are indexed by MMDApp::EnglishUI(): 0 Japanese, 1 English,
// 2 Chinese. The settings page and the editor use the same order so a row
// never needs a separate translation table.
//
// A nonzero command clicks a main-window control. Surface pick uses the
// viewport under the pointer and has no corresponding button.
struct EditableAction {
    const char *id;
    int command;
    const wchar_t *group[3];
    const wchar_t *label[3];
    const wchar_t *description[3];
};
// A shortcut the legacy input pump or another window consumes directly.
// These are listed read-only so the settings page can show the complete
// keyboard map instead of only the rebindable part.
struct FixedShortcut {
    const wchar_t *group[3];
    const wchar_t *label[3];
    const wchar_t *keys[3];
};

const std::vector<EditableAction> &EditableActions();
const std::vector<FixedShortcut> &FixedShortcuts();
// "F5", "Ctrl+F9"; empty for an unbound chord.
std::wstring ChordText(unsigned chord);
// Same VK / HOTKEYF encoding as the editor. Zero disables surface picking.
WORD SurfacePickChord();
bool MatchesSurfacePick(unsigned button, WPARAM mouseFlags);
void ObserveFunctionKey(const MSG &message, bool consumed);
// Localized row used by the shortcut editor and the settings page.
std::wstring EditableText(std::size_t index, int language);
std::wstring FixedText(std::size_t index, int language);
// Re-read the persisted bindings so displayed rows follow an import.
void Reload();
void Show(MMDApp *, HWND owner);
void Transfer(MMDApp *, HWND owner, bool importing);
bool ValidSection(std::string_view json);
bool TransferFile(const std::filesystem::path &path, bool importing);
bool MatchesKeyboardBinding(unsigned key, BYTE mods);
bool Handle(MMDApp *, const MSG &);
}
}
