#pragma once
#include <windows.h>
namespace mikumikustudio {
class MMDApp;
namespace system_settings_ui {
constexpr unsigned kCommand = 32812;
struct HistoryPreferences {
    bool recordAdjustments=false;
    unsigned steps=32;
    unsigned memoryMiB=64;
};
HistoryPreferences HistoryPreference() noexcept;
bool RecordAdjustmentsPreference() noexcept;
constexpr unsigned kCenterCommand = 32823;
HMENU DisplayedHelpPopup();
// True when `popup` is one of the submenus that is showing inside the parked
// Help popup. Such an initialization must leave the displayed popup untouched.
bool IsDisplayedHelpSubmenu(HMENU);
void PrepareHelpPopup(MMDApp*, HMENU);
void RestoreHelpPopup(HMENU = nullptr);
void EnsureItem(MMDApp*);
bool HandleCommand(MMDApp*, unsigned);
}
}
